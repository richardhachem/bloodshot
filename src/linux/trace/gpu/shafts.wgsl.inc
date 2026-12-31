// Light shafts. Mirrors shafts.c, which has the notes and the random keys.
// Four passes, told apart by cam.iteration: the depth of every pixel, the
// march at half resolution, the upsample, and a march of its own for each
// pixel that no neighbour stands for. cam.first and cam.end bound the steps
// of one submission, counted over all lamps in the order of the CPU's sum.
@group(0) @binding(7) var<storage,read_write> fog:array<vec4f>;
fn airPhase(mu:f32,g:f32)->f32 {
    let a=max(1.e-10,1.+g*g-2.*g*clamp(mu,-1.,1.));
    return (1.-g*g)/(4.*pi*a*sqrt(a));
}
fn airDensity(p:vec3f)->f32 {
    if(hasFogAirExt) {return volumeDensityWorld(p);}
    if(cam.dust.y!=0.) {return volumeDensity(p,false);}
    if(cam.box.w>0. && cam.extent.w!=0.) {return rim(p);}
    return 1.;
}
fn mistTrans(r:Ray,end:f32,phase:f32)->vec3f {
    var optical=vec3f(0);
    for(var j=0u;j<cam.mists;j++) {
        let o=objects[objects[cam.draws-1u-j].light];
        optical+=o.medium.xyz*mistColumn(o,r,end,.5,fract(phase+.618034*f32(j))).x;
    }
    return exp(-optical);
}
// The part of the view ray inside a lamp's cone, empty when its end is not
// beyond its start.
fn coneSpan(m:Object,r:Ray,span:vec2f)->vec2f {
    let spot=m.finish.w==5.;
    if(!spot && !(m.finish.w==8. && m.cone.y>=0.)) {return span;}
    let edge=m.cone.y;
    if(edge>.99999) {return span;}
    let miss=vec2f(0);
    let aperture=select(0.,.5*(length(m.x.xyz)+length(m.y.xyz))*1.001,spot);
    let ball=select(m.lamp.z*1.001,0.,spot || m.lamp.z<=0.);
    let c=max(0.,edge-1.e-4);
    let axis=unit(m.z.xyz);
    let h0=dot(r.o-m.offset.xyz,axis)+ball;let hd=dot(r.d,axis);
    var t0=span.x;var t1=span.y;
    if(abs(hd)<1.e-9) {
        if(h0<0.) {return miss;}
    } else if(hd>0.) {t0=max(t0,-h0/hd);}
    else {t1=min(t1,-h0/hd);}
    if(t1<=t0) {return miss;}
    if(c<=0.) {return vec2f(t0,t1);}
    let s=sqrt(max(1.e-8,1.-c*c));
    let co=(r.o+t0*r.d)-(m.offset.xyz-axis*(select(ball,aperture*c,spot)/s));
    let cv=dot(co,axis);
    let qa=hd*hd-c*c;let qb=cv*hd-c*c*dot(co,r.d);let qc=cv*cv-c*c*dot(co,co);
    var low=0.;var high=t1-t0;
    if(abs(qa)<1.e-7) {
        if(abs(qb)<1.e-9) {
            if(qc<0.) {return miss;}
        } else if(qb>0.) {low=max(low,-qc/(2.*qb));}
        else {high=min(high,-qc/(2.*qb));}
    } else {
        let disc=qb*qb-qa*qc;
        let root=sqrt(max(0.,disc));
        if(qa<0.) {
            if(disc<=0.) {return miss;}
            low=max(low,(-qb+root)/qa);
            high=min(high,(-qb-root)/qa);
        } else if(disc>0.) {
            if(hd>0.) {low=max(low,(-qb+root)/qa);}
            else {high=min(high,(-qb-root)/qa);}
        }
    }
    return vec2f(t0+low,t0+high);
}
fn beams(r:Ray,reach:f32,seed:u32)->vec3f {
    let clip=chord(r.o,r.d,reach,false);
    if(clip.y<=0.) {return vec3f(0);}
    let n=u32(cam.dust.x);
    let shift=random01(seed);
    let guided=cam.shutter.y>0.;
    var sum=vec3f(0);
    for(var j=cam.first/n;j<cam.lights && j*n<cam.end;j++) {
        let id=objects[j].light;
        let m=objects[id];
        if(m.lamp.x==0. || m.finish.w==4.) {continue;}
        let sun=m.finish.w==6.;let point=m.finish.w==8.;
        var span=vec2f(clip.x,clip.x+clip.y);
        if(guided) {
            span=coneSpan(m,r,span);
            if(span.y<=span.x) {continue;}
        }
        let to=m.offset.xyz-r.o;
        let mid=dot(r.d,to);
        let radius=select(.35*sqrt(m.nx.w),max(sqrt(max(0.,m.cone.z)),m.lamp.z),point);
        let d=max(length(to-r.d*mid),max(.001,radius));
        let start=atan((span.x-mid)/d);
        let arc=atan((span.y-mid)/d)-start;
        let key=hash32(seed+j*13u);
        let base=(vec2f(f32(key&65535u),f32(key>>16u))+.5)/65536.;
        for(var k=max(cam.first,j*n)-j*n;k<min(n,cam.end-j*n);k++) {
            let u=(f32(k)+fract(shift+.618033989*f32(k)+.381966*f32(j)))/f32(n);
            var jac=span.y-span.x;
            var t=span.x+jac*u;
            if(guided && !sun && arc>1.e-6) {
                let a=tan(start+u*arc);
                t=clamp(mid+d*a,span.x,span.y);
                jac=arc*d*(1.+a*a);
            }
            let p=r.o+r.d*t;
            let x=fract(base.x+.754877666*f32(k));let y=fract(base.y+.569840296*f32(k));
            var flux:vec3f;var dir:vec3f;var dist=far;
            if(sun) {
                let z=1.-x*(1.-m.cone.x);
                dir=basis(-m.z.xyz)*vec3f(disk(y,1.-z*z),z);
                flux=m.emit.xyz*(2./(1.+m.cone.x));
            } else if(point && m.lamp.z>0.) {
                let to=m.offset.xyz-p;
                let ball=towardBall(to,m.lamp.z,x,y);
                if(ball.gain==0.) {continue;}
                dir=ball.d;dist=ball.dist;
                flux=pointFlux(m,-dir,dot(to,to))*ball.gain;
                if(peak(flux)<=0.) {continue;}
            } else {
                var at=m.offset.xyz;
                if(!point) {at+=(x-.5)*m.x.xyz+(y-.5)*m.y.xyz;}
                let delta=at-p;
                dist=length(delta);
                if(dist<1.e-8) {continue;}
                dir=delta/dist;
                if(point) {flux=pointFlux(m,-dir,dot(delta,delta));}
                else {flux=emitted(id,at,-dir)*min(tau,abs(dot(m.z.xyz,dir))*m.nx.w/sq(dist));}
                if(peak(flux)<=0.) {continue;}
            }
            flux*=visibilityFrom(Ray(p,dir),dist,random01(key+k),0.,lampIgnore(m));
            if(peak(flux)<=0.) {continue;}
            let path=hash32(key+k+0x321au);
            if(cam.mists!=0u) {
                flux*=mistTrans(r,t,random01(path^0x51a7u));
                if(peak(flux)<=0.) {continue;}
            }
            let density=airDensity(p);
            if(density==0.) {continue;}
            // To the eye, then to the lamp. One call site: it inlines the noise.
            var clear=1.;
            var way=Ray(r.o,r.d);var length0=t;var salt=path;
            for(var side=0u;side<2u;side++) {
                clear*=attenuationWorld(way.o,way.d,length0,salt);
                way=Ray(p,dir);length0=dist;salt=path^0x36184du;
            }
            let mu=dot(dir,r.d);
            var phase=airPhase(mu,cam.air.z);
            if(hasFogAirExt) {
                let second=airExt0();
                if(second.y>0.) {phase=mix(phase,airPhase(mu,second.x),second.y);}
            }
            var share=flux*(m.lamp.x*phase*cam.air.x*density*clear*jac);
            if(hasFogAirExt) {
                let limit=airExt1().y;
                if(limit>0. && peak(share)>limit) {share*=limit/peak(share);}
            }
            sum+=share/f32(n);
        }
    }
    return sum;
}
fn upsample(p:vec2u,coarse:vec2u,base:u32,depth:f32)->vec4f {
    if(cam.reuse.w==0.) {return vec4f(fog[base+coarse.x*(p.y/2u)+p.x/2u].xyz,depth);}
    var sum=vec3f(0);var mass=0.;
    let range=max(.001,.035*depth);
    for(var j=-2;j<=2;j++) {
        for(var i=-2;i<=2;i++) {
            let q=vec2i(p/2u)+vec2i(i,j);
            if(any(q<vec2i(0)) || any(q>=vec2i(coarse))) {continue;}
            let value=fog[base+u32(q.y)*coarse.x+u32(q.x)];
            let k=exp2(-.44*(sq(f32(q.x)-.5*f32(p.x))+sq(f32(q.y)-.5*f32(p.y)))-sq((depth-value.w)/range));
            sum+=k*value.xyz;
            mass+=k;
        }
    }
    // A negative depth asks for the march of this pixel.
    if(mass>1.e-7) {return vec4f(sum/mass,depth);}
    return vec4f(0,0,0,-depth);
}
@compute @workgroup_size(8,8)
fn shafts(@builtin(global_invocation_id) id:vec3u) {
    let coarse=(cam.size+1u)/2u;
    let base=cam.size.x*cam.size.y;
    let size=select(cam.size,coarse,cam.iteration==1u);
    let p=vec2u(id.x,id.y+cam.origin);
    if(p.x>=size.x || id.y>=cam.rows || p.y>=size.y) {return;}
    let at=p.y*cam.size.x+p.x;
    if(cam.iteration==2u) {
        fog[at]=upsample(p,coarse,base,fog[at].w);
        return;
    }
    // A coarse pixel looks through the middle of every other pixel, as on the CPU.
    let march=cam.iteration==1u;
    let ray=pinhole(lens(.5),select(p,2u*p,march));
    if(cam.iteration==0u) {
        fog[at]=vec4f(0,0,0,intersect(ray,.5,1u,cam.air.w).t);
        return;
    }
    let to=select(at,base+p.y*coarse.x+p.x,march);
    var depth=-fog[at].w;
    var seed=hash32(at);
    if(march) {
        depth=fog[2u*at].w;
        seed=hash32(to-base+u32(cam.history.x)*0x9e3779b9u);
    }
    if(!(depth>0.)) {return;}
    var sum=vec3f(0);
    if(cam.first>0u) {sum=fog[to].xyz;}
    fog[to]=vec4f(sum+beams(ray,depth,seed),select(-depth,depth,march));
}
