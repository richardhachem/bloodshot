// The film grade as compute passes. optics.h, negative.c, bloom.c and aperture.c are the
// reference: keep every formula and tap position in step with them. srgb, rnd, grain, tooth
// and grain_rgb_g come from the shutter module this file is compiled with, so the 2D grade and
// the plate finish share one grain. Bindings overlap the shutter's, never within an entry point.
struct Grade {
    slots:array<vec4f,12>, // the CinemaGrade block, by BS_CINEMA_* index
    size:vec2u, plate:u32, split:u32, // scene-linear input; halation has its own threshold
    knee:vec4f,  // bloom threshold, knee, halation threshold, knee
    look:vec4f,  // vignette falloff, contrast, dispersion, ambient radius
    lens:vec4f,  // distortion, gate weave x and y in pixels, flicker gain
    soft:vec4f,  // diffusion, softness, corner softness, 65 mm stock
    dye:vec4f,   // subtractive saturation, print warmth, toe lift, toe warmth
    flare:vec4f, // halation spread, star, veil, coating
    core:vec4u, tail:vec4u, stop:vec4u, // rasters in `light`: first texel, width, height
    aim:vec4f,   // aperture centroid, rms radius, flux
    burst:vec4f, // core and bundle strength, scale to 1080p, stellar
    src:vec4u, dst:vec4u, a:vec4f, // this pass
}
@group(0) @binding(0) var<uniform> g:Grade;
@group(0) @binding(1) var<storage,read> film:array<vec4f>;
@group(0) @binding(4) var<storage,read_write> light:array<vec4f>;
@group(0) @binding(5) var<storage,read_write> view:array<vec4f>;
@group(0) @binding(6) var<storage,read> kernel:array<f32>;

const LUMA=vec3f(.2126,.7152,.0722);
fn slot(i:u32)->f32 { return g.slots[i/4u][i%4u]; }
fn peak(v:vec3f)->f32 { return max(v.x,max(v.y,v.z)); }
fn trough(v:vec3f)->f32 { return min(v.x,min(v.y,v.z)); }
// Test the bits: a shader compiler may assume that no NaN reaches a comparison.
fn finite(v:vec3f)->vec3f {
    let inf=vec3u(0x7f800000u);
    return select(v,vec3f(0),(bitcast<vec3u>(v)&inf)==inf);
}
fn decode_srgb(x:vec3f)->vec3f {
    return select(x/12.92,pow((x+.055)/1.055,vec3f(2.4)),x>vec3f(.04045));
}
fn film_at(q:vec2i)->vec4f {
    let c=vec2u(clamp(q,vec2i(0),vec2i(g.size)-1));
    let v=film[c.y*g.size.x+c.x];
    if(g.plate==0u){return saturate(v);}
    return vec4f(finite(v.rgb),v.a);
}
fn film_tap(pos:vec2f)->vec4f {
    let s=clamp(pos,vec2f(0),vec2f(g.size-1u));
    let i=vec2i(s);
    let f=s-vec2f(i);
    return mix(mix(film_at(i),film_at(i+vec2i(1,0)),f.x),mix(film_at(i+vec2i(0,1)),film_at(i+1),f.x),f.y);
}
fn light_at(r:vec4u,q:vec2i)->vec4f {
    let c=vec2u(clamp(q,vec2i(0),vec2i(r.yz)-1));
    return light[r.x+c.y*r.y+c.x];
}
fn light_tap(r:vec4u,pos:vec2f)->vec4f {
    let s=clamp(pos,vec2f(0),vec2f(r.yz-1u));
    let i=vec2i(s);
    let f=s-vec2f(i);
    return mix(mix(light_at(r,i),light_at(r,i+vec2i(1,0)),f.x),
               mix(light_at(r,i+vec2i(0,1)),light_at(r,i+1),f.x),f.y);
}
// Zero outside the raster: energy that leaves the aperture plane is gone.
fn open_at(r:vec4u,q:vec2i)->vec4f {
    if(any(q<vec2i(0))||any(q>=vec2i(r.yz))){return vec4f(0);}
    return light[r.x+u32(q.y)*r.y+u32(q.x)];
}
fn open_tap(r:vec4u,pos:vec2f)->vec4f {
    let i=vec2i(floor(pos));
    let f=pos-floor(pos);
    return mix(mix(open_at(r,i),open_at(r,i+vec2i(1,0)),f.x),
               mix(open_at(r,i+vec2i(0,1)),open_at(r,i+1),f.x),f.y);
}
fn put(id:vec3u,v:vec4f) { light[g.dst.x+id.y*g.dst.y+id.x]=v; }

@compute @workgroup_size(8,8)
fn decode(@builtin(global_invocation_id) id:vec3u) {
    if(any(id.xy>=g.size)){return;}
    let c=unpack4x8unorm(dst[id.y*g.src.y+id.x]);
    view[id.y*g.size.x+id.x]=vec4f(decode_srgb(c.bgr),c.a);
}

// Quarter-resolution light for the two Gaussians: four bilinear taps of a plate, or the plain
// mean of the 2D canvas's 4x4 block, whose missing edge texels count as black.
fn over_knee(m:f32,th:f32,k:f32)->f32 {
    let s=min(2.*k,max(0.,m-th+k));
    return max(s*(s/(4.*k+1e-5)),m-th)/max(1e-5,m);
}
@compute @workgroup_size(8,8)
fn gather(@builtin(global_invocation_id) id:vec3u) {
    if(any(id.xy>=g.dst.yz)){return;}
    let base=id.xy*4u;
    let taps=select(16u,4u,g.plate!=0u);
    var glow=vec3f(0);
    var stain=vec3f(0);
    for(var t=0u;t<taps;t++) {
        var c:vec3f;
        if(g.plate!=0u) {
            c=film_tap(vec2f(base)+.5+2.*vec2f(f32(t&1u),f32(t>>1u))).rgb;
        } else {
            let q=base+vec2u(t&3u,t>>2u);
            if(any(q>=g.size)){continue;}
            c=film_at(vec2i(q)).rgb;
        }
        let m=peak(c);
        glow+=c*(over_knee(m,g.knee.x,g.knee.y)/f32(taps));
        stain+=c*(over_knee(m,g.knee.z,g.knee.w)/f32(taps));
    }
    put(id,vec4f(glow,dot(stain,vec3f(.55,.35,.1))));
}
@compute @workgroup_size(8,8)
fn blur(@builtin(global_invocation_id) id:vec3u) {
    if(any(id.xy>=g.dst.yz)){return;}
    let q=vec2i(id.xy);
    let way=vec2i(g.a.zw);
    let base=u32(g.a.y);
    var c=kernel[base]*light_at(g.src,q);
    for(var j=1;j<=i32(g.a.x);j++) {
        c+=kernel[base+u32(j)]*(light_at(g.src,q+j*way)+light_at(g.src,q-j*way));
    }
    put(id,c);
}

// The bloom pyramid, half size to 1/128. Alpha carries the halation response.
@compute @workgroup_size(8,8)
fn extract(@builtin(global_invocation_id) id:vec3u) {
    if(any(id.xy>=g.dst.yz)){return;}
    var glow=vec3f(0);
    var stain=vec3f(0);
    for(var t=0u;t<4u;t++) {
        let c=film_at(vec2i(2u*id.xy+vec2u(t&1u,t>>1u))).rgb;
        let m=peak(c);
        let lift=select(1.+2.*m*m,1.,g.plate!=0u)/max(m,1e-5);
        let r=min(vec2f(2),max(vec2f(0),(m-g.knee.xz)/g.knee.yw+1.))*.5;
        let e=lift*.25*max(m-g.knee.xz,g.knee.yw*r*r);
        glow+=c*e.x;
        stain+=c*e.y;
    }
    put(id,vec4f(glow,dot(stain,vec3f(.65,.27,.08))));
}
fn diagonals(r:vec4u,q:vec2f,d:f32)->vec4f {
    return light_tap(r,q-d)+light_tap(r,q+vec2f(d,-d))+light_tap(r,q+vec2f(-d,d))+light_tap(r,q+d);
}
fn scaled(id:vec3u)->vec2f { return (vec2f(id.xy)+.5)*vec2f(g.src.yz)/vec2f(g.dst.yz)-.5; }
@compute @workgroup_size(8,8)
fn reduce(@builtin(global_invocation_id) id:vec3u) {
    if(any(id.xy>=g.dst.yz)){return;}
    let q=scaled(id);
    put(id,(4.*light_tap(g.src,q)+diagonals(g.src,q,1.))*.125);
}
@compute @workgroup_size(8,8)
fn expand(@builtin(global_invocation_id) id:vec3u) {
    if(any(id.xy>=g.dst.yz)){return;}
    let q=scaled(id);
    let x=vec2f(1,0);
    var v=(2.*diagonals(g.src,q,.5)+light_tap(g.src,q-x)+light_tap(g.src,q+x)+
           light_tap(g.src,q-x.yx)+light_tap(g.src,q+x.yx))/12.;
    if(g.a.z>0.) {
        var wings=vec3f(0);
        for(var t=1;t<=4;t++) {
            let d=vec2f(f32(t)*(.65+.25*g.a.z),0);
            wings+=f32(5-t)*(light_tap(g.src,q+d).rgb+light_tap(g.src,q-d).rgb);
        }
        v=vec4f(mix(v.rgb,wings*.05,g.a.z/(g.a.z+2.)),v.a);
    }
    let old=light[g.dst.x+id.y*g.dst.y+id.x];
    put(id,old+(v-old)*g.a.xxxy);
}

// The aperture's spread. aperture.c meters the same excess for the centroid and flux.
const AXES=array<vec2f,4>(vec2f(.956305,.292372),vec2f(.224951,.974370),vec2f(-.731354,.681998),vec2f(1,0));
@compute @workgroup_size(8,8)
fn energy(@builtin(global_invocation_id) id:vec3u) {
    if(any(id.xy>=g.dst.yz)){return;}
    var sum=0.;
    for(var t=0u;t<4u;t++) {
        let q=2u*id.xy+vec2u(t&1u,t>>1u);
        if(any(q>=g.size)){continue;}
        let c=film_at(vec2i(q));
        let l=peak(c.rgb);
        let a=select(max(l-4.,0.)*smoothstep(4.,10.,l),finite(c.aaa).x,g.burst.w>0.);
        sum+=.25*max(0.,a);
    }
    put(id,vec4f(sum));
}
@compute @workgroup_size(8,8)
fn scatter(@builtin(global_invocation_id) id:vec3u) {
    if(any(id.xy>=g.dst.yz)){return;}
    var sum=0.;
    for(var j=-1;j<=1;j++){for(var i=-1;i<=1;i++) {
        sum+=open_tap(g.src,vec2f(id.xy)+g.a.x*vec2f(f32(i),f32(j))).x*f32((2-abs(i))*(2-abs(j)));
    }}
    put(id,vec4f(sum/16.));
}
@compute @workgroup_size(8,8)
fn blades(@builtin(global_invocation_id) id:vec3u) {
    if(any(id.xy>=g.dst.yz)){return;}
    let q=vec2f(id.xy);
    var c=open_at(g.src,vec2i(id.xy));
    for(var k=0;k<4;k++) {
        let d=AXES[k]*g.a.x;
        let f=select(g.a.y,g.a.z,k==3);
        let near=open_tap(g.src,q-d)[k]+open_tap(g.src,q+d)[k];
        let far=open_tap(g.src,q-2.*d)[k]+open_tap(g.src,q+2.*d)[k];
        c[k]=(c[k]+f*(near+f*far))/(1.+2.*f*(1.+f));
    }
    put(id,c);
}
fn pupil(p:vec2f,way:vec2f,radius:f32,softness:f32)->f32 {
    let q=p/radius;
    let off=length(q-.21*way);
    let outer=1.1+softness;
    if(off>=outer){return 0.;}
    let h=length(q+way*(.09*dot(q,way)));
    let cover=1.-smoothstep(.64,1.+softness,h);
    let e=(h-.92)/softness;
    return (1.-smoothstep(.73,outer,off))*(cover*(.44+.18*h)+.36*exp(-e*e));
}
fn coating(p:vec2f)->vec3f {
    let c=g.aim.xy*g.burst.z;
    let way=c/max(1.,length(c));
    let rms=g.aim.z;
    let flux=g.aim.w;
    let r=length(p-c);
    let wash=.88*exp(-r/(158.+.51*rms))+.2*exp(-r/586.);
    var v=g.flare.z*wash*(.53+.47*smoothstep(50.,15000.,flux))*vec3f(1,.49,.19);
    if(g.flare.w>0.) {
        let compact=1./(1.+.014*rms);
        let a=.16*rms;
        let b=.09+.23*(1.-compact);
        var ghosts=vec3f(.043,.51,.69)*pupil(p+.78*c,way,34.+a,b);
        ghosts+=vec3f(.081,.14,.53)*pupil(p+.86*c,way,51.+a,b+.12);
        ghosts+=vec3f(.45,.15,.036)*pupil(p+1.51*c,way,92.+a,b+.39);
        ghosts+=vec3f(.61,.071,.025)*pupil(p+.27*c,way,16.+.52*a,b+.17);
        ghosts+=vec3f(.94,.52,.16)*pupil(p-.39*c,way,7.+.26*a,b+.16);
        ghosts+=vec3f(.09,.35,.21)*pupil(p+2.01*c,way,28.+a,b+.16);
        v+=g.flare.w*(.52+.92*compact)*ghosts;
    }
    return flux/(flux+1.3)*v;
}
fn burst_core(p:vec2f,stretch0:f32,stock:f32)->vec3f {
    let stellar=g.burst.w>0.;
    let delta=(p-g.aim.xy)*g.burst.z;
    let r=length(delta);
    var v=vec3f(1,.67,.34)*(132./(1.+.044*r*r)*exp(-r*.017));
    v+=vec3f(1,.41,.16)*(.48*exp(-.013*r));
    let w=1.26+.003*r;
    let blade=select(1.,w/length(vec2f(w,.016*r)),stellar);
    var line=vec3f(0);
    for(var k=0;k<3;k++) {
        let across=delta.y*AXES[k].x-delta.x*AXES[k].y;
        let spectrum=(across*blade/w)*vec3f(.9,1,1.1225);
        line+=1./(1.+spectrum*spectrum);
        if(stock>0.) {
            let side=(abs(across)-r*vec3f(.0159,.0137,.0118))*(blade/(.83+.0014*r));
            line+=stock*.27*exp(-side*side);
        }
    }
    v+=vec3f(1,.71,.48)*line*(blade*4.4*exp(-r*(.015-stock*.003)));
    let width=1.+.0019*r;
    let ax=abs(delta.x);
    let cyl=select(1.,width/length(vec2f(width,.055*delta.x)),stellar);
    let stretch=stretch0*cyl;
    if(stock>0.) {
        let u=(delta.y+vec3f(-.0026,0,.0026)*delta.x)*(cyl/width);
        v+=stock*vec3f(.43,.67,.95)*stretch*exp(-ax*.0038)/(1.+u*u);
        v+=stock*vec3f(1,.40,.09)*exp(-r*.0087)*.21;
    }
    let f=delta.y*cyl/(1.3+.002*r);
    v+=vec3f(1,.51,.25)*stretch*.56*exp(-ax*.0056)/(1.+f*f);
    if(stock<1.) {
        let s2=g.burst.z*g.burst.z;
        let a=p+.72*g.aim.xy;
        let b=p+1.36*g.aim.xy;
        let c=p-.38*g.aim.xy;
        v+=(1.-stock)*(vec3f(.028,.058,.052)*exp(-dot(a,a)*s2/900.)+
                       vec3f(.014,.004,.002)*exp(-dot(b,b)*s2/3364.)+
                       vec3f(.028,.008,.004)*exp(-dot(c,c)*s2/64.));
    }
    return v;
}
fn diffraction(uv:vec2f)->vec3f {
    let d=light_tap(g.stop,uv*vec2f(g.stop.yz)-.5);
    let a=d.x+d.y+d.z;
    let stretch=clamp(slot(15u)-1.,0.,6.);
    let stock=g.soft.w;
    var v=a*.11*vec3f(1,.64,.33)+d.w*.083*stretch*vec3f(1,.44,.19);
    v+=g.burst.y*(a*1.09*vec3f(1,.77,.53)+d.w*vec3f(.37,.64,.96));
    let p=(uv-.5)*vec2f(g.size);
    if(g.burst.x>=.0001){v+=g.burst.x*burst_core(p,stretch,stock);}
    v*=g.flare.y;
    if(g.aim.w>0. && (g.flare.z>0. || g.flare.w>0.)){v+=coating(p*g.burst.z);}
    return v;
}

fn soften(s:vec2f,centre:vec3f,sigma:f32)->vec3f {
    let d=max(1.,sigma*.85);
    let w1=exp(-.5*(d*d)/(sigma*sigma));
    if(w1<1e-5){return centre;}
    let w2=w1*w1;
    let x=vec2f(d,0);
    let y=vec2f(0,d);
    var acc=centre+(film_tap(s+x).rgb+film_tap(s-x).rgb+film_tap(s+y).rgb+film_tap(s-y).rgb)*w1;
    var sum=1.+4.*w1;
    if(w2>=1e-5) {
        acc+=(film_tap(s+x+y).rgb+film_tap(s+x-y).rgb+film_tap(s-x+y).rgb+film_tap(s-x-y).rgb)*w2;
        sum+=4.*w2;
    }
    if(sigma>1.8) {
        let t=min(1.,(sigma-1.8)*1.25);
        let w3=w2*w2*(t*t*(3.-2.*t));
        acc+=(film_tap(s+2.*x).rgb+film_tap(s-2.*x).rgb+film_tap(s+2.*y).rgb+film_tap(s-2.*y).rgb)*w3;
        sum+=4.*w3;
    }
    return acc/sum;
}
// Everything the lens and the emulsion add, up to and including the vignette, in linear light.
fn exposed(id:vec2u)->vec3f {
    let size=vec2f(g.size);
    let uv=(vec2f(id)+.5)/size;
    let aspect=size.x/size.y;
    let d=(uv-.5)*vec2f(aspect,1);
    let r2=dot(d,d)*4./(1.+aspect*aspect);
    var suv=uv;
    var s=vec2f(id);
    var centre=film_at(vec2i(id)).rgb;
    if(g.lens.x!=0. || any(g.lens.yz!=vec2f(0))) {
        let k1=g.lens.x;
        suv=.5+(uv-.5)*((1.-k1*r2)*select(1.,1./(1.-k1),k1<0.))+g.lens.yz/size;
        s=suv*size-.5;
        centre=film_tap(s).rgb;
    }
    var c=centre;
    if(g.soft.x>0.) {
        let e=min(.76,.51*size.y/1080.);
        let h=film_tap(s-e).rgb+film_tap(s+vec2f(-e,e)).rgb+film_tap(s+vec2f(e,-e)).rgb+film_tap(s+e).rgb;
        c=mix(c,h*.25,g.soft.x);
    }
    let sigma=(g.soft.y+g.soft.z*r2)*size.x/1920.;
    if(sigma>.01){c=soften(s,c,sigma);}
    let stock=g.soft.w;
    if(g.look.z>0.) {
        let tangent=smoothstep(.88,1.,sqrt(r2));
        let ab=g.look.z/max(1e-6,length(d))*mix(d*r2,vec2f(-d.y,d.x)*tangent,stock);
        c.r=max(0.,c.r+film_tap(s-ab).r-centre.r);
        c.b=max(0.,c.b+film_tap(s+ab).b-centre.b);
    }
    if(slot(10u)>0.) {
        let e=(uv-vec2f(slot(11u),slot(12u)))*vec2f(aspect,1)/g.look.w;
        c+=vec3f(slot(7u),slot(8u),slot(9u))*slot(10u)*exp(-dot(e,e))*(1.-saturate(c));
    }
    if(g.tail.y>0u) {
        let q=(s+.5)*.25-.5;
        let far=light_tap(g.tail,q);
        c+=mix(light_tap(g.core,q).rgb,far.rgb,.45)*slot(2u);
        c+=vec3f(1,.26,.08)*(far.a*slot(3u));
    } else if(g.core.y>0u) {
        let a=light_tap(g.core,(s+.5)*.5-.5);
        var red=mix(vec3f(1,.095,.035),vec3f(1,.025,.009),stock);
        red=mix(red,vec3f(1,.14,.028),g.flare.x*.55);
        c+=a.rgb*slot(2u)+red*(slot(3u)*select(mix(a.a,a.r,.7*stock),a.a,g.split!=0u));
    }
    if(g.stop.y>0u){c+=diffraction(suv);}
    let fall=1.+g.look.x*r2;
    return c/(fall*fall);
}

fn agx(scene:vec3f,contrast:f32)->vec3f {
    var x=saturate((log2(max(AGX_INSET*scene,vec3f(AGX_FLOOR)))+AGX_OFFSET)/AGX_RANGE);
    if(contrast!=1.){x=saturate((x-AGX_PIVOT)*contrast+AGX_PIVOT);}
    let a=x*x;
    let b=a*a;
    let y=AGX_C6*b*a+AGX_C5*b*x+AGX_C4*b+AGX_C3*a*x+AGX_C2*a+AGX_C1*x+AGX_C0;
    return pow(saturate(AGX_OUTSET*y),vec3f(AGX_GAMMA));
}
fn ocio_hue(c:vec3f)->f32 {
    let mx=peak(c);
    let d=mx-trough(c);
    if(d<=0.){return 0.;}
    var h=(c.r-c.g)/d+4.;
    if(mx==c.r){h=(c.g-c.b)/d;}else if(mx==c.g){h=(c.b-c.r)/d+2.;}
    h/=6.;
    return select(h,h+1.,h<0.);
}
fn ocio_curve(x:vec3f)->vec3f {
    let s=select(vec3f(OCIO_HI),vec3f(OCIO_LO),x<vec3f(OCIO_XP));
    let t=max(OCIO_SLOPE*(x-OCIO_XP)/s,vec3f(0));
    return s*(t/pow(1.+t*sqrt(t),vec3f(2./3.)))+OCIO_YP;
}
fn ocio_guard(y:f32)->f32 { return select(0.,saturate(pow(max(y,1e-30),OCIO_GUARD)),y>0.); }
fn agx_ocio(scene:vec3f,contrast:f32)->vec3f {
    let c=OCIO_INSET*max(scene,vec3f(0));
    let pre=ocio_hue(c);
    var l=(log2(max(c,vec3f(OCIO_FLOOR)))+OCIO_OFFSET)/AGX_RANGE;
    l=clamp((l-AGX_PIVOT)*contrast+AGX_PIVOT,vec3f(-OCIO_CLAMP),vec3f(OCIO_CLAMP));
    var y=pow(max(ocio_curve(l),vec3f(0)),vec3f(OCIO_GAMMA));
    let mn=trough(y);
    let d=peak(y)-mn;
    if(d>1e-12) {
        var post=ocio_hue(y);
        if(post-pre>.5){post-=1.;}else if(post-pre< -.5){post+=1.;}
        let h=fract(pre+OCIO_KEEP*(post-pre))*6.;
        y=mn+saturate(abs((h+vec3f(0,4,2))%6.-3.)-1.)*d;
    }
    y=OCIO_OUTSET*y;
    let low=trough(y);
    if(low<0.) {
        var lum=dot(y,OCIO_LUM);
        lum=mix(2.*lum-low,lum,ocio_guard(lum));
        let up=y-low;
        var n=dot(up,OCIO_LUM);
        n=mix(2.*n,n,ocio_guard(n));
        y=up*select(1.,lum/max(n,1e-12),n>lum);
    }
    return saturate(y);
}
fn release_print(v:vec3f)->vec3f {
    let y=dot(v,LUMA);
    var c=(y+(v-y)*(1.04+.10*(1.-y)))*(.86+.18*smoothstep(.024,.405,y));
    c*=mix(vec3f(1),vec3f(1.05,.78,.86),saturate(2.7*(c.r-max(c.g,c.b))));
    let toe=exp(-y*13.);
    c*=mix(vec3f(1),vec3f(.83,.965,1.12),toe);
    c+=vec3f(.00118,.00171,.00370)*toe;
    return saturate(c)*mix(vec3f(1),vec3f(1,.976,.903),smoothstep(.47,.995,y));
}
fn chemistry(v:vec3f)->vec3f {
    var c=v;
    let warm=g.dye.y;
    if(warm!=0.) {
        let y=dot(c,LUMA);
        let gain=1.+warm*select(vec3f(.14,-.025,-.13),vec3f(.14,.03,-.17),warm>0.);
        c=saturate(c*mix(vec3f(1),gain,smoothstep(.02,.38,y)*(1.-.25*smoothstep(.82,1.,y))));
    }
    if(g.dye.z>0.) {
        let toe=exp(-dot(c,LUMA)*16.);
        let t=g.dye.w;
        let tint=select(vec3f(max(1.+.36*t,.25),1.-.10*t,1.-.34*t),
                        vec3f(1.+.28*t,1.+.14*t,max(1.-.42*t,.25)),t>=0.);
        c=saturate(c*mix(vec3f(1),tint,toe*.45)+tint*(g.dye.z*toe));
    }
    return c;
}
@compute @workgroup_size(8,8)
fn develop(@builtin(global_invocation_id) id:vec3u) {
    if(any(id.xy>=g.size)){return;}
    var c=exposed(id.xy)*g.lens.w;
    if(g.dye.x>0.) {
        let e=max(c,vec3f(0));
        let mx=peak(e);
        let chroma=select(0.,(mx-trough(e))/mx,mx>1e-5);
        c*=max(1.-g.dye.x*chroma*chroma/(1.+max(mx-1.5,0.)*.25)*.72,.35);
    }
    if(slot(21u)>.5){c=agx_ocio(c,g.look.y);}else{c=agx(c,g.look.y);}
    if(g.soft.w>0.){c=mix(c,release_print(c),g.soft.w);}
    view[id.y*g.size.x+id.x]=vec4f(chemistry(c),1);
}

// The 2D canvas: display transfer, paper tooth and grain, as in cinema_post_run.
fn textured(id:vec2u,light:vec3f)->vec3f {
    var c=srgb(saturate(light));
    let paper=slot(14u);
    if(paper!=0.) {
        let uv=(vec2f(id)+.5)*459./f32(g.size.y);
        c*=1.-.24*paper*(1.-saturate(4.*tooth(uv,4u)-1.1));
        c+=.025*paper*saturate(2.6-4.*tooth(uv,9u))*(1.-c);
    }
    let strength=slot(6u);
    if(strength>0.) {
        let l=dot(c,LUMA);
        if(slot(24u)>0. || slot(25u)>0.) {
            let l2=l*l;
            let w=smoothstep(0.,.14,l)*(.2+.8*(1.-smoothstep(.45,1.,l)))*(1.-l2*l2);
            c+=grain_rgb_g(id,f32(g.size.x),clamp(slot(24u),0.,GRAIN_SIZE_MAX),saturate(slot(25u)))*(strength*w);
        } else {
            c+=grain(id)*strength*(1.-l*l)*(.4+.6*smoothstep(0.,.2,l));
        }
    }
    return c;
}
@compute @workgroup_size(8,8)
fn finish8(@builtin(global_invocation_id) id:vec3u) {
    if(any(id.xy>=g.size)){return;}
    var c=textured(id.xy,exposed(id.xy));
    let delta=rnd(id.xy,0x51ed270bu)-rnd(id.xy,0xb5297a4du);
    c+=delta/255.*saturate(255.*min(c,1.-c));
    let i=id.y*g.size.x+id.x;
    dst[i]=pack4x8unorm(vec4f(c.bgr,film[i].a));
}
@compute @workgroup_size(8,8)
fn finish_linear(@builtin(global_invocation_id) id:vec3u) {
    if(any(id.xy>=g.size)){return;}
    let i=id.y*g.size.x+id.x;
    var c=saturate(exposed(id.xy));
    // Untextured light is never rounded through the display transfer.
    if(slot(14u)!=0. || slot(6u)>0.){c=decode_srgb(saturate(textured(id.xy,c)));}
    view[i]=vec4f(c,saturate(film[i].a));
}
