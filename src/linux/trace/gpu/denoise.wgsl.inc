// filter.c on the GPU, for a trace that splits diffuse from glossy light.
// Keep the two in step: same kernel, same range stops, same constants, and
// comments on why only there. One dispatch is one à trous pass.
struct Pass {
    width:u32, rows:u32, step:i32, last:u32,
    history:u32, wide:u32, coverage:f32, budget:f32,
    phiN2:f32, phiZ:f32, cone:f32, pupil:f32,
    focus:f32,
}
struct Surface { normal:vec3f, z:f32, tint:vec3f, rough:f32, }
struct Key { id:u32, second:f32, }
@group(0) @binding(0) var<uniform> f:Pass;
@group(0) @binding(1) var<storage,read> surfaces:array<Surface>;
@group(0) @binding(2) var<storage,read> keys:array<Key>;
// Two per pixel, diffuse then glossy. The last pass writes one, their sum.
@group(0) @binding(3) var<storage,read> source:array<vec4f>;
@group(0) @binding(4) var<storage,read_write> result:array<vec4f>;

const none=0xffffffffu;
const kernel=array<f32,5>(1.,4.,6.,4.,1.);
fn sq(x:f32)->f32 {return x*x;}
fn lum(v:vec3f)->f32 {return dot(v,vec3f(.2126,.7152,.0722));}
fn finite(v:vec4f)->bool {return all((bitcast<vec4u>(v)&vec4u(0x7f800000u))!=vec4u(0x7f800000u));}
fn exposed(p:u32)->vec4f {return source[2u*p]+source[2u*p+1u];}

struct Sum { light:vec3f, mass:f32, variance:f32, self_:f32, }
fn add(s:ptr<function,Sum>,value:vec3f,variance:f32,k:f32,center:bool) {
    if(!(k>0.)) {return;}
    if(center) {(*s).self_=k;}
    (*s).light+=value*k;
    (*s).mass+=k;
    (*s).variance+=variance*k*k;
}
fn protect(center:vec4f,edge:bool,rough:f32)->f32 {
    let power=dot(center.xyz,center.xyz)/3.;
    let cv2=(center.w+sq(.28))/(power+1.e-5);
    let signal=saturate(1.-2.*cv2);
    var keep=.375*sq(signal);
    if(edge) {keep=sq(saturate(1.-6.*cv2));}
    else if(rough<0.) {keep=max(.56*saturate(4.*power),.8*signal);}
    return keep*saturate((f.budget-1.)/3.);
}
fn finish(center:vec4f,s:Sum,tint:vec3f,edge:bool,coverage:f32,rough:f32)->vec4f {
    if(!finite(center) || !(s.mass>0.) || !finite(vec4f(s.light,s.variance))) {return center;}
    var light=s.light*tint/s.mass;
    var variance=s.variance/sq(s.mass);
    if(f.history==0u) {
        let amount=select(1.,coverage,edge)*(1.-protect(center,edge,rough));
        if(amount<1.) {
            light=center.xyz+(light-center.xyz)*amount;
            let raw=1.-amount;
            variance=sq(amount)*variance+raw*(raw+2.*amount*s.self_/s.mass)*center.w;
        }
    }
    let q=vec4f(light,variance);
    return select(center,q,finite(q));
}
// Range stop on the light alone, for one lobe of a surface pixel.
fn gate(contrast:f32,here:f32,there:f32,noise:f32,cap:f32)->f32 {
    let reach=min(cap,.012+.08*max(0.,.5*(here+there))+2.35*noise);
    return 1./(1.+sq(contrast/reach));
}
fn surface(p:u32,at:vec2i)->array<vec4f,2> {
    let g=surfaces[p];
    let key=keys[p];
    let center=source[2u*p];
    let gloss=source[2u*p+1u];
    let tint=max(g.tint,vec3f(1.e-4));
    let ref_=center.xyz/tint;
    let clum=lum(center.xyz);let cw=max(0.,center.w);
    let glum=lum(gloss.xyz);let gw=max(0.,gloss.w);
    let scale=max(.01,lum(g.tint));
    var cap=1.e30;
    if(f.history==0u && g.rough<0.) {cap=.08+2.*glum+sqrt(gw);}
    let lobed=f.wide==0u && g.rough>=0. && g.rough<.5;
    let unit2=select(0.,sq(f32(f.step)*f.cone*g.z),lobed);
    let r4=select(0.,sq(sq(g.rough)),lobed);
    let size=vec2i(i32(f.width),i32(f.rows));
    var diffuse=Sum();
    var glossy=Sum();
    for(var j=-2;j<=2;j++) {
        for(var i=-2;i<=2;i++) {
            let b=at+vec2i(i,j)*f.step;
            if(any(b<vec2i(0)) || any(b>=size)) {continue;}
            let q=u32(b.y)*f.width+u32(b.x);
            if(keys[q].id!=key.id) {continue;}
            var lobe=1.;
            // The nearer reflection rules; where one ray missed, the other's does.
            let far=keys[q].second;
            let second=select(max(key.second,far),min(key.second,far),key.second>0. && far>0.);
            if(lobed && second>0.) {
                let d2=f32(i*i+j*j)*unit2;let c2=sq(second)*r4;
                lobe=select(1./sq(1.+d2/max(1.e-12,c2)),0.,d2>19.*c2);
            }
            let h=surfaces[q];
            let dn=g.normal-h.normal;let da=g.tint-h.tint;
            let dz=abs(g.z-h.z)/max(.0001,f.phiZ*f32(f.step)*min(g.z,h.z));
            let k=kernel[i+2]*kernel[j+2]*
                exp2(-dot(dn,dn)/f.phiN2-dz-5.*dot(da,da)-3.*abs(g.rough-h.rough));
            let tap=source[2u*q];
            if(finite(tap)) {
                let value=tap.xyz/max(h.tint,vec3f(1.e-4));
                let contrast=length(value-ref_)*sqrt(1./3.)*scale;
                add(&diffuse,value,tap.w,k*gate(contrast,clum,lum(tap.xyz),sqrt(max(0.,tap.w)+cw),1.e30),q==p);
            }
            let other=source[2u*q+1u];
            if(lobe>0. && finite(other)) {
                let contrast=length(other.xyz-gloss.xyz)*sqrt(1./3.);
                add(&glossy,other.xyz,other.w,
                    k*lobe*gate(contrast,glum,lum(other.xyz),sqrt(max(0.,other.w)+gw),cap),q==p);
            }
        }
    }
    return array<vec4f,2>(finish(center,diffuse,tint,false,0.,g.rough),
                          finish(gloss,glossy,vec3f(1),false,0.,g.rough));
}
// A pixel of mixed coverage or defocus: compare rings of exposed light. filter.c
// gathers its 7x7 window first; here a private array that size costs every
// pixel of every pass, and made the filter six times slower.
fn ring(at:i32,o:vec2i)->f32 {
    let w=i32(f.width);
    var delta=0.;var light=0.;
    for(var y=-1;y<=1;y++) {
        for(var x=-1;x<=1;x++) {
            if(x==0 && y==0) {continue;}
            let p=exposed(u32(at+y*w+x));
            let q=exposed(u32(at+(y+o.y)*w+x+o.x));
            let d=p.xyz-q.xyz;
            delta+=max(0.,dot(d,d)-3.*(p.w+q.w));
            light+=dot(p.xyz,p.xyz)+dot(q.xyz,q.xyz);
        }
    }
    return 1./(1.+sq(delta/(24.*sq(.14)+.14*light)));
}
fn silhouette(p:u32,at:vec2i,coverage:f32)->vec4f {
    let center=exposed(p);
    let clum=lum(center.xyz);let cw=max(0.,center.w);
    let size=vec2i(i32(f.width),i32(f.rows));
    let inside=all(at>=vec2i(3)) && all(at+3<size);
    var s=Sum();
    for(var j=-2;j<=2;j++) {
        for(var i=-2;i<=2;i++) {
            let b=at+vec2i(i,j);
            if(any(b<vec2i(0)) || any(b>=size)) {continue;}
            let q=u32(b.y)*f.width+u32(b.x);
            let tap=exposed(q);
            if(!finite(tap)) {continue;}
            let d=tap.xyz-center.xyz;
            var k=kernel[i+2]*kernel[j+2];
            if(!inside) {
                let reach=.012+.08*max(0.,.5*(clum+lum(tap.xyz)))+2.35*sqrt(max(0.,tap.w)+cw)+.18;
                k/=1.+sq(length(d)*sqrt(1./3.)/reach);
            } else if(q!=p) {
                let v=sq(.16+.18*clum)+9.*max(0.,center.w+tap.w);
                k*=ring(i32(p),vec2i(i,j))/(1.+sq(max(0.,dot(d,d)/(3.*v)-1.)));
            }
            add(&s,tap.xyz,tap.w,k,q==p);
        }
    }
    return finish(center,s,vec3f(1),true,coverage,surfaces[p].rough);
}
@compute @workgroup_size(8,8)
fn denoise(@builtin(global_invocation_id) id:vec3u) {
    if(id.x>=f.width || id.y>=f.rows) {return;}
    let p=id.y*f.width+id.x;
    let at=vec2i(id.xy);
    let key=keys[p];
    // f.coverage is already zero except in the last pass without history.
    var edge=key.id==none-1u;
    var coverage=select(0.,f.coverage,edge);
    if(!edge && f.pupil>0. && key.id!=none) {
        let blur=smoothstep(.45,2.4,f.pupil*abs(1./max(.0001,surfaces[p].z)-f.focus));
        if(blur>0.) {edge=true;coverage=f.coverage*blur;}
    }
    var out=array<vec4f,2>(source[2u*p],source[2u*p+1u]);
    if(edge && coverage>0.) {
        result[p]=silhouette(p,at,coverage);
        return;
    }
    // Polished and clear surfaces take the wide steps only to filter coverage.
    if(!edge && !(surfaces[p].rough<0. && f.step>=4 && !(f.coverage>0.))) {out=surface(p,at);}
    if(f.last!=0u) {result[p]=out[0]+out[1];}
    else {result[2u*p]=out[0];result[2u*p+1u]=out[1];}
}
