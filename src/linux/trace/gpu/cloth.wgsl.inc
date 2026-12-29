// Woven cloth, as in surface.c, bsdf.c and cloth_microcyl.h: two crossing yarns,
// microcylinder sheen, a forward lobe and gaps between the threads.
// dispatch.c leaves this file out of every scene without them.
const hasCloth=true;
struct Cloth {
    on:bool, fiber:bool, share:f32, tail:vec3f, tailDiel:vec3f, fwd:vec2f, weft:bool,
    alpha:vec2f, f0:vec3f, boost:vec3f, // of the weft
    eR:vec3f, eTt:vec3f, eWeft:vec3f, scales:vec4f, weftScales:vec4f, split:vec2f,
}
// packet.c writes these rows per draw:
// 0 weft tint, weft roughness   1 warp and weft cover, forward g and weight
// 2 TT weight, TT roughness, R weight, weft anisotropy   3 fiber tint
// 4 MaskRefs of the warp and of fuzz weight, roughness and color   5 any set, specular_aa, triplanar scale,
// wetness on mesh UVs   6 to 11 see weather.wgsl.inc
fn clothRow(id:u32,k:u32)->vec4f {return aux[cam.cloth+12u*id+k];}
fn clothOn(id:u32)->bool {return clothRow(id,5u).x!=0.;}
fn clothAa(id:u32)->f32 {return clothRow(id,5u).y;}
fn triScale(id:u32)->f32 {return clothRow(id,5u).z;}
fn wetMesh(id:u32)->bool {return clothRow(id,5u).w!=0.;}
fn clothMasks(id:u32)->vec4u {return vec4u(clothRow(id,4u));}
fn clothForward(id:u32)->vec2f {return min(clothRow(id,1u).zw,vec2f(.9,1));}
fn weftRough(id:u32)->f32 {return clothRow(id,0u).w;}
// Set while a mask reads its alpha channel. Every map read checks it, so it stays
// out of scenes without cloth: there the check alone made tracing 35% slower.
var<private> alphaTap:bool=false;
fn tapAlpha(on:bool) {alphaTap=on;}
fn texelRgb(i:u32)->vec3f {
    let t=bitcast<vec4f>(texelAt(i));
    return select(t.xyz,t.www,alphaTap);
}
fn maskUv(ref0:u32,uv:UV,scale:f32)->UV {
    if((ref0&0x400000u)==0u || scale==1. || abs(scale)<=1.e-12) {return uv;}
    let inv=1./scale;
    return UV((uv.st-vec2f(0,1))*inv+vec2f(0,1),uv.dx*inv,uv.dy*inv);
}
fn maskValue(ref0:u32,x:f32)->f32 {return select(x,1.-x,(ref0&0x40000u)!=0u);}
fn masked(ref0:u32,x:f32,base:f32)->f32 {
    let v=maskValue(ref0,x);
    return saturate(select(base*v,v,(ref0&0x80000u)!=0u));
}
// What the k-th mask of clothMasks changes.
fn clothMask(s:ptr<function,Surface>,id:u32,k:u32,texel:vec3f) {
    let ref0=clothMasks(id)[k];
    let at=(ref0>>16u)&3u; // for alpha, texelRgb puts it in x
    let x=select(select(texel.x,texel.y,at==1u),texel.z,at==2u);
    if(k==1u) {(*s).nap.w=masked(ref0,x,(*s).nap.w);return;}
    if(k==2u) {(*s).napRough=masked(ref0,x,(*s).napRough);return;}
    if(k==3u) {
        let c=(*s).nap.xyz;
        (*s).nap=vec4f(masked(ref0,texel.x,c.x),masked(ref0,texel.y,c.y),masked(ref0,texel.z,c.z),(*s).nap.w);
        return;
    }
    // The filtered share of warp on top. Both yarns stay where it is partial.
    let cover=saturate(maskValue(ref0,x));
    let tint=clothRow(id,0u).xyz;
    let aniso=-max(clothRow(id,2u).w,1.e-6);
    if(cover<=1.e-5) {
        (*s).base*=tint;(*s).rough=(*s).yarn.z;(*s).yarn.x=aniso;
    } else if(cover<1.-1.e-5) {
        (*s).base*=mix(tint,vec3f(1),cover);
        (*s).yarn.x=aniso;(*s).yarn.y=1.-cover;
    }
}
fn slopes(alpha:f32,aniso:f32)->vec2f {
    let a=sqrt(1.-.92*abs(aniso));
    let axis=max(vec2f(.0004),alpha*vec2f(1./a,a));
    return select(axis,axis.yx,aniso<0.);
}
fn clothScales(rRough:f32,ttRough:f32,aniso:f32)->vec4f {
    let k=saturate(abs(aniso));
    let r=clamp(.5*max(.015,sq(rRough)),.012,2.);
    let t=clamp(.5*max(.025,sq(ttRough)),.02,2.);
    return vec4f(r,clamp(mix(r,1.5,k),.012,4.),t,clamp(mix(t,2.5,k),.02,4.));
}
fn clothSplit(r:f32,tt:f32)->f32 {
    if(r<=1.e-6) {return 0.;}
    if(tt<=1.e-6) {return 1.;}
    return clamp(r/(r+tt),.1,.9);
}
struct Tint { specular:vec3f, tail:f32, d0:f32, wet:f32, coat:f32, }
// Replaces finish()'s specular lobe and its layering; returns the albedo.
fn clothFinish(l:ptr<function,Closure>,s:Surface,alpha:f32,aniso:f32,t:Tint)->vec3f {
    let id=(*l).id;
    let st=t.specular;
    let fd=(*l).f0Diel;
    let dual=s.yarn.y>0.;
    let share=s.yarn.y;
    let finish0=clothRow(id,0u).xyz;
    (*l).cloth.share=share;
    var tailDiel=vec3f(t.tail);
    if(any(st!=vec3f(1))) {tailDiel=(t.tail*(1.-t.d0))*st/max(vec3f(1)-fd,vec3f(1.e-6));}
    let tail=mix(tailDiel,vec3f(1),s.metal);
    (*l).cloth.tail=tail;
    (*l).cloth.tailDiel=tailDiel;
    var weftA=alpha;
    if(dual) {
        weftA=sq(s.yarn.z);
        if(t.coat>0.) {weftA=sqrt(min(1.,sq(weftA)+t.coat));}
        (*l).cloth.alpha=slopes(weftA,s.yarn.x);
        (*l).cloth.f0=(*l).f0;
        if(s.metal>0.) {
            let own=saturate(s.base/max(mix(finish0,vec3f(1),1.-share),vec3f(1.e-4)))*t.wet;
            (*l).f0=mix(fd,own,s.metal);
            (*l).cloth.f0=mix(fd,own*finish0,s.metal);
        }
    }
    let tt=clothRow(id,2u);
    if(tt.x>0. || tt.z>0.) {
        // R + TT: a crisp Fresnel-scaled lobe above a broad one with the dye.
        let c=1.-saturate((*l).view.z);
        let p5=sq(sq(c))*c;
        let ttRough=max(.04,tt.y);
        let eRd=saturate(tt.z*(fd+(1.-fd)*(tailDiel*p5)));
        let eR=saturate(tt.z*((*l).f0+(1.-(*l).f0)*(tail*p5)));
        let dye=clothRow(id,3u).xyz;
        var over=vec3f(1);
        if(clothRow(id,4u).x!=0.) {over=finish0;}
        let body=(1.-eRd)*((1.-s.metal)*tt.x*s.ao);
        let eTt=body*select(dye,dye*over,s.yarn.x!=0. && !dual);
        let rough=sqrt(alpha);
        (*l).cloth.fiber=true;
        (*l).cloth.weft=aniso<0.;
        (*l).cloth.eR=eR;
        (*l).cloth.eTt=eTt;
        (*l).cloth.scales=clothScales(rough,max(ttRough,rough),aniso);
        (*l).cloth.split.x=clothSplit(peak(eR),peak(eTt));
        var albedo=eR+eTt;
        if(dual) {
            let other=sqrt(weftA);
            let e=body*(dye*over);
            (*l).cloth.eWeft=e;
            (*l).cloth.weftScales=clothScales(other,max(ttRough,other),s.yarn.x);
            (*l).cloth.split.y=clothSplit(peak(eR),peak(e));
            albedo=mix(albedo,eR+e,share);
        }
        (*l).remaining=saturate((1.-eRd)*(1.-tt.x));
        return albedo;
    }
    var albedo=vec3f(0);
    var diel=vec3f(0);
    for(var j=0u;j<select(1u,2u,dual);j++) {
        let weft=j==1u;
        let e=energy((*l).view,sqrt(select(alpha,weftA,weft)),select(aniso,s.yarn.x,weft));
        let gain=(1.-e.x)/max(.0001,e.x);
        let f0=select((*l).f0,(*l).cloth.f0,weft);
        let boost=1.+f0*gain;
        let part=boost*(f0*e.x+(1.-f0)*(tail*e.y));
        let below=(1.+fd*gain)*(fd*e.x+(1.-fd)*(tailDiel*e.y));
        if(weft) {
            (*l).cloth.boost=boost;
            albedo=mix(albedo,part,share);
            diel=mix(diel,below,share);
        } else {
            (*l).boost=boost;
            albedo=part;
            diel=below;
        }
    }
    (*l).remaining=saturate(1.-diel);
    if(s.metal>0. && s.metal<1.) {
        (*l).remaining=min((*l).remaining,saturate((1.-albedo)/(1.-s.metal)));
    }
    return albedo;
}
fn yarnLogistic(x:f32,s:f32)->f32 {
    let e=exp(-abs(x)/s);
    return select(e/(1.+e),1./(1.+e),x>=0.);
}
// A logistic lobe around mu, cut off at -1 and 1; integrates to 1.
fn trimmed(x:f32,mu:f32,s:f32)->f32 {
    let e=exp(-abs(x-mu)/s);
    let d=1.+e;
    return e/(s*d*d)/max(yarnLogistic(1.-mu,s)-yarnLogistic(-1.-mu,s),1.e-6);
}
fn trimmedSample(u:f32,mu:f32,s:f32)->f32 {
    let p=clamp(mix(yarnLogistic(-1.-mu,s),yarnLogistic(1.-mu,s),u),1.e-7,1.-1.e-7);
    return clamp(mu+s*log(p/(1.-p)),-.999999,.999999);
}
// Sines along the yarn and across it. The warp runs along y, the weft along x.
fn yarnAngles(d:vec3f,weft:bool)->vec3f {
    let q=select(d.yx,d.xy,weft);
    let s=clamp(q.x,-.999999,.999999);
    let c=sqrt(max(1.e-12,1.-s*s));
    return vec3f(s,clamp(q.y/c,-1.,1.),c);
}
struct ClothGloss { pdf:f32, gloss:vec3f, scale:vec3f, }
fn yarnGloss(v:vec3f,d:vec3f,weft:bool,sc:vec4f,eR:vec3f,eTt:vec3f,pr:f32)->vec4f {
    let a=yarnAngles(v,weft);let b=yarnAngles(d,weft);
    let c=clamp(d.z/b.z,0.,1.);
    var r=0.;var t=0.;
    if(pr>0.) {r=trimmed(b.x,-a.x,sc.x)*trimmed(b.y,-a.y,sc.y)*c;}
    if(pr<1.) {t=trimmed(b.x,-a.x,sc.z)*trimmed(b.y,-a.y,sc.w)*c;}
    return vec4f(eR*r+eTt*t,pr*r+(1.-pr)*t);
}
fn clothGloss(l:Closure,d:vec3f,h:vec3f,p5:f32)->ClothGloss {
    let v=l.view;
    if(l.cloth.fiber) {
        var g=yarnGloss(v,d,l.cloth.weft,l.cloth.scales,l.cloth.eR,l.cloth.eTt,l.cloth.split.x);
        if(l.cloth.share>0.) {
            g=mix(g,yarnGloss(v,d,true,l.cloth.weftScales,l.cloth.eR,l.cloth.eWeft,l.cloth.split.y),l.cloth.share);
        }
        return ClothGloss(g.w,g.xyz,l.remaining);
    }
    var pdf=density(v,h,l.alpha);
    var gloss=pdf*(l.f0+(1.-l.f0)*(l.cloth.tail*p5))*smith(d,l.alpha)*l.boost;
    if(l.cloth.share>0.) {
        let w=density(v,h,l.cloth.alpha);
        let f=l.cloth.f0+(1.-l.cloth.f0)*(l.cloth.tail*p5);
        gloss=mix(gloss,w*f*smith(d,l.cloth.alpha)*l.cloth.boost,l.cloth.share);
        pdf=mix(pdf,w,l.cloth.share);
    }
    return ClothGloss(pdf,gloss,min(1.-(l.f0Diel+(1.-l.f0Diel)*(l.cloth.tailDiel*p5)),l.remaining));
}
// Continues with the part of `z` that chose the specular lobe.
fn clothSample(l:Closure,z:f32,a:f32,b:f32)->vec3f {
    let share=l.cloth.share;
    if(!l.cloth.fiber) {
        let weft=share>0. && z>=l.pc+l.ps*(1.-share);
        return reflect(-l.view,normalSample(l.view,select(l.alpha,l.cloth.alpha,weft),disk(a,b)));
    }
    var u=clamp((z-l.pc)/max(l.ps,1.e-7),0.,.9999999);
    var weft=false;
    if(share>0.) {
        weft=u>=1.-share;
        u=select(u/max(1.-share,1.e-7),(u-(1.-share))/max(share,1.e-7),weft);
    }
    let sc=select(l.cloth.scales,l.cloth.weftScales,weft);
    let q=select(sc.zw,sc.xy,u<select(l.cloth.split.x,l.cloth.split.y,weft));
    let along=weft || l.cloth.weft;
    let v=yarnAngles(l.view,along);
    let s=trimmedSample(a,-v.x,q.x);
    let t=trimmedSample(b,-v.y,q.y);
    let c=sqrt(max(0.,1.-s*s));
    let w=c*t;
    return unit(vec3f(select(vec2f(w,s),vec2f(s,w),along),max(1.e-6,c*sqrt(max(0.,1.-t*t)))));
}
// Henyey-Greenstein around the straight ray, folded into the far hemisphere.
fn forwardPhase(mu:f32,g:f32)->f32 {
    let d=max(1.e-6,1.+g*g-2.*g*clamp(mu,-1.,1.));
    return (1.-g*g)*(.25/pi)/(d*sqrt(d));
}
fn forwardPdf(v:vec3f,d:vec3f,g:f32)->f32 {
    let f=-unit(v);
    return forwardPhase(dot(d,f),g)+forwardPhase(dot(vec3f(d.xy,-d.z),f),g);
}
fn forwardSample(v:vec3f,g:f32,a:f32,b:f32)->vec3f {
    var mu=2.*a-1.;
    if(abs(g)>=.001) {mu=(1.+g*g-sq((1.-g*g)/(1.-g+2.*g*a)))/(2.*g);}
    mu=clamp(mu,-1.,1.);
    let r=sqrt(saturate(1.-mu*mu));
    var d=basis(-unit(v))*vec3f(cos(tau*b)*r,sin(tau*b)*r,mu);
    d.z=-max(1.e-6,abs(d.z));
    return unit(d);
}
// The share of light that passes straight between the yarns.
fn sheerGap(h:Hit,d:vec3f,time:f32)->f32 {
    let cover=clothRow(h.id,1u).xy;
    if(cover.x<=0. && cover.y<=0.) {return 0.;}
    let f=face(h,time);
    let q=d*faceAxes(f,f.normal);
    return max(0.,1.-cover.x/sqrt(max(1.e-12,q.z*q.z+q.y*q.y)))*
           max(0.,1.-cover.y/sqrt(max(1.e-12,q.z*q.z+q.x*q.x)));
}
