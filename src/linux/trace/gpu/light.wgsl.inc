struct Light { d:vec3f, length:f32, power:vec3f, pdf:f32, delta:bool, star:u32, skip:u32, specularScale:f32, lamp:u32, }
fn balance(a:f32,b:f32)->f32 {return 1./(1.+sq(b/max(1.e-30,a)));}
fn cell(i:u32)->vec4f {return bitcast<vec4f>(texelAt(cam.skyOffset+i));}
fn domeLinear()->bool {return hasEnvLinear && cam.env.x>0. && cam.env.x!=floor(cam.env.x);}
// Match dome.c: repeat in longitude (u), clamp to edge in latitude (v).
fn domeBilinear(u:f32,v:f32)->vec3f {
    let fw=f32(cam.skySize.x);let fh=f32(cam.skySize.y);
    let fx=u*fw-.5;let fy=clamp(v*fh-.5,0.,fh-1.);
    let ix=floor(fx);let iy=floor(fy);
    let tx=fx-ix;let ty=fy-iy;
    let w=i32(cam.skySize.x);
    let x0=u32(((i32(ix)%w)+w)%w);let x1=(x0+1u)%cam.skySize.x;
    let y0=u32(iy);let y1=min(y0+1u,cam.skySize.y-1u);
    let r0=y0*cam.skySize.x;let r1=y1*cam.skySize.x;
    return mix(mix(cell(r0+x0).xyz,cell(r0+x1).xyz,tx),
               mix(cell(r1+x0).xyz,cell(r1+x1).xyz,tx),ty);
}
fn skyCell(i:u32,dir:vec3f)->Light {
    let v=cell(i);
    let a=pi/f32(cam.skySize.y);
    let b=(f32(i/cam.skySize.x)+.5)*a;
    let area=(2.*tau/f32(cam.skySize.x))*sin(b)*sin(.5*a);
    return Light(dir,far,v.xyz*cam.env.y,cam.envP*(cell(i+1u).w-v.w)/area,false,none,0u,1.,0u);
}
fn skyEval(d:vec3f)->Light {
    // WGSL atan2(0, 0) is indeterminate; match CPU atan2f(0, 0) == 0 at poles.
    var az=0.;
    if(d.x!=0. || d.z!=0.) {az=atan2(d.x,d.z);}
    var u=fract(.5+(cam.env.z-az)/tau);
    let v=acos(clamp(d.y,-1.,1.))/pi;
    if(domeLinear() && u>=1.) {u=0.;}
    let q=min(cam.skySize-1u,vec2u(vec2f(u,v)*vec2f(cam.skySize)));
    var light=skyCell(q.y*cam.skySize.x+q.x,d);
    if(domeLinear()) {light.power=domeBilinear(u,v)*cam.env.y;}
    return light;
}
// The disks in the sky that `d` meets. Tallies them times `scale`.
fn distantDisk(o:Object,d:vec3f,pdf:f32,scale:vec3f)->vec3f {
    let k=o.cone.x;
    if(!(o.finish.w==6. && k<1. && -dot(d,o.z.xyz)>=k)) {return vec3f(0);}
    let p=(1.-cam.envP)*o.ny.w/(tau*(1.-k));
    let light=o.emit.xyz*(select(1.,balance(pdf,p),pdf>0.)/(pi*(1.-k)*(1.+k)));
    tally(lampGroup(o),scale*light);
    return light;
}
fn distantDisks(d:vec3f,pdf:f32,scale:vec3f)->vec3f {
    var sum=vec3f(0);
    let base=cam.lightTree;
    if(base!=0u) {
        let count=indexAt(base+3u);
        let off=base+indexAt(base+6u);
        for(var j=0u;j<count;j++) {sum+=distantDisk(objects[indexAt(off+2u*j)],d,pdf,scale);}
        return sum;
    }
    for(var j=0u;j<cam.lights;j++) {sum+=distantDisk(objects[objects[j].light],d,pdf,scale);}
    return sum;
}
// Both escapes tally what they return times `scale`.
fn escapeDirect(d:vec3f,pdf:f32,scale:vec3f)->vec3f {
    var sky=vec3f(0);
    if(cam.envP>0.) {
        let light=skyEval(d);
        sky+=light.power*select(1.,balance(pdf,light.pdf),pdf>0.);
    }
    tally(0u,scale*sky);
    return sky+distantDisks(d,pdf,scale);
}
fn escape(d:vec3f,pdf:f32,back:u32,primary:bool,scale:vec3f)->vec3f {
    var sky=cam.sky.xyz+cam.dome.xyz*pow(saturate(d.y),cam.dome.w);
    if(back!=none) {sky=aux[back].xyz;}
    else if(cam.envP>0.) {
        let light=skyEval(d);
        var e=light.power;
        if(hasFogAirExt && primary) {e*=envCamGain();}
        sky+=e*select(1.,balance(pdf,light.pdf),pdf>0.);
    }
    tally(0u,scale*sky);
    return sky+distantDisks(d,pdf,scale);
}
fn studioBackface(m:Object,outgoing:vec3f)->bool {
    return (m.finish.w==2. || m.finish.w==-3.) && m.cone.x>0. && dot(m.z.xyz,outgoing)<=0.;
}
fn lampSpecScale(m:Object)->f32 {
    let k=m.finish.w;
    return select(1.,m.lamp.w,k==1. || k==2. || k==3. || k==7. || k==8. || k==-3.);
}
fn lampDiffScale(m:Object)->f32 {
    return select(1.,0.,m.finish.w==-3. && m.cone.y>0.);
}
fn lampHiddenField(m:Object)->bool {
    let k=m.finish.w;
    return (k==5. && m.lamp.w==2.) || ((k==2. || k==7.) && m.lamp.w==0.);
}
fn lampIgnore(m:Object)->u32 {
    let k=m.finish.w;
    if(k==5.) {return (u32(m.offset.w)>>1u)&255u;}
    if(k==1. || k==2. || k==3. || k==7. || k==8.) {return u32(m.cone.w);}
    return 0u;
}
// Conservative, unbiased local importance picking for 2..16 lights. Mirrors
// src/linux/trace/light_pick.h so away-facing spotlights, one-sided studio
// panels, and distant high-power lamps cannot starve weak local lights. When
// cam.lightTree != 0, the SAOH light tree (light_tree.wgsl.inc) runs instead.
const smallLightPickMax: u32 = 16u;
struct LightPick { id:u32, pmf:f32, }
fn isFiniteF32(x:f32)->bool {return (bitcast<u32>(x)&0x7f800000u)!=0x7f800000u;}
fn smallLightActive()->bool {return cam.lights>1u && cam.lights<=smallLightPickMax;}
fn ltCosSub(sa:f32,ca:f32,sb:f32,cb:f32)->f32 {
    return select(clamp(ca*cb+sa*sb,-1.,1.),1.,ca>=cb);
}
fn lightPickNormal(s:Surface,l:Closure)->vec3f {
    if((hasFiber && l.fiber) || l.through>0.) {return vec3f(0);}
    if(hasCoat && l.coat>0. && dot(l.coatAxes[2],s.axes[2])<.9999) {return vec3f(0);}
    return s.axes[2];
}
// lamp_pick.h prepares what does not depend on the point.
const lampDistant=1u; const lampPoint=2u; const lampOmni=4u;
const lampTwoSided=8u; const lampCone=16u; const lampBack=32u;
fn smallLightWeight(k:u32,p:vec3f,n:vec3f)->f32 {
    let flux=cam.lamp[k].flux;
    if(!(flux>0.)) {return 0.;}
    let kind=cam.lamp[k].kind;
    let point=(kind&lampPoint)!=0u;
    let x=cam.lamp[k].x;let r2=cam.lamp[k].r2;let r=sqrt(r2);
    let toC=cam.lamp[k].center-p;
    let d2c=dot(toC,toC);
    let dc=sqrt(d2c);
    let near=-1.e-5*max(1.,dc+r);
    let along=dot(n,toC);
    let hasN=dot(n,n)>.25;
    if(hasN && along+select(.5*(abs(dot(n,x))+abs(dot(n,cam.lamp[k].y))),r,point)<=near) {return 0.;}
    let axial=-dot(cam.lamp[k].z,toC);
    if((kind&lampBack)!=0u && axial+cam.lamp[k].back<=near) {return 0.;}
    let d2eff=max(d2c+select(0.,x.x,point),max(.25*r2,1.e-4));
    var emitF=1.;var recvF=1.;
    if(d2c>r2*1.0002 && d2c>1.e-20) {
        let invDc=1./dc;
        let sinU=min(1.,r*invDc);
        let cosU=sqrt(max(0.,1.-sinU*sinU));
        if((kind&lampOmni)==0u) {
            var cosT=axial*invDc;
            if((kind&lampTwoSided)!=0u) {cosT=abs(cosT);}
            cosT=clamp(cosT,-1.,1.);
            let cosTp=select(cosT,ltCosSub(sqrt(max(0.,1.-cosT*cosT)),cosT,sinU,cosU),r>0.);
            if(cosTp<=cam.lamp[k].cosE-2.e-4) {return 0.;}
            emitF=select(max(cosTp,1.e-4),1.,point);
            if((kind&lampCone)!=0u) {
                let outer=cam.lamp[k].cosOuter;let inner=cam.lamp[k].cosIn;
                if(inner>outer) {emitF*=max(smoothstep(outer,inner,cosTp+2.e-4),1.e-4);}
            }
        }
        if(hasN) {
            let cosI=clamp(along*invDc,-1.,1.);
            let cosIp=select(cosI,ltCosSub(sqrt(max(0.,1.-cosI*cosI)),cosI,sinU,cosU),r>0.);
            if(cosIp<=-2.e-4) {return 0.;}
            recvF=max(cosIp,1.e-4);
        }
    }
    let imp=(flux*emitF*recvF)/d2eff;
    let bits=bitcast<u32>(imp);
    if(bits>=0x80000000u || bits==0u || bits>0x7f800000u) {return 0.;}
    return select(clamp(imp,1.e-28,1.e28),1.e28,bits==0x7f800000u);
}
// Keeps distant emitters (stars, directional disks) at their exact stored joint
// PMF `m.ny.w * (1 - envP)` so escape() and star BSDF-hit MIS stay unchanged.
fn smallLightSample(p:vec3f,n:vec3f,uIn:f32)->LightPick {
    let rest=1.-cam.envP;
    if(!(rest>0.)) {return LightPick(none,0.);}
    let count=cam.lights;
    var ws:array<f32,16>;
    let distMass=cam.distantMass;let finMass=cam.finiteMass;
    var wSumRaw=0.;var live=0u;var lastLive=0u;
    for(var k=0u;k<count;k++) {
        let wt=smallLightWeight(k,p,n);
        ws[k]=wt;
        if(wt>0.) {wSumRaw+=wt;live+=1u;lastLive=k;}
    }
    let allMass=distMass+finMass;
    if(!(allMass>0.)) {return LightPick(none,0.);}
    let oneMinusUlp=bitcast<f32>(0x3f7fffffu);
    let u=clamp(uIn,0.,oneMinusUlp);
    let pDistCond=select(0.,distMass/allMass,distMass>0.);
    if(distMass>0. && u<pDistCond) {
        let goal=(u/pDistCond)*distMass;
        var run=0.;var chosen=none;var chosenPmf=0.;
        for(var k=0u;k<count;k++) {
            if((cam.lamp[k].kind&lampDistant)==0u) {continue;}
            chosen=cam.lamp[k].id;chosenPmf=cam.lamp[k].pmf;run+=chosenPmf;
            if(goal<run) {break;}
        }
        if(chosen==none) {return LightPick(none,0.);}
        let out=chosenPmf*rest;
        if(!(out>0.)) {return LightPick(none,0.);}
        return LightPick(chosen,out);
    }
    if(live==0u || !(wSumRaw>0.) || !(finMass>0.)) {return LightPick(none,0.);}
    let pf=1.-pDistCond;
    if(!(pf>0.)) {return LightPick(none,0.);}
    let pFinJoint=rest*pf;
    if(!(pFinJoint>0.)) {return LightPick(none,0.);}
    if(live==1u) {return LightPick(cam.lamp[lastLive].id,pFinJoint);}
    let uf=select(u,min((u-pDistCond)/pf,oneMinusUlp),pDistCond>0.);
    let floorW=1.e-6*wSumRaw;
    let wSum=wSumRaw+f32(live)*floorW;
    let goal=uf*wSum;
    var run=0.;var chosenW=0.;var chosen=lastLive;
    for(var k=0u;k<count;k++) {
        let wt=ws[k];
        if(!(wt>0.)) {continue;}
        let we=wt+floorW;
        chosen=k;chosenW=we;run+=we;
        if(goal<run) {break;}
    }
    let out=pFinJoint*(chosenW/wSum);
    if(!(out>0.)) {return LightPick(none,0.);}
    return LightPick(cam.lamp[chosen].id,out);
}
fn smallLightPmf(targetId:u32,p:vec3f,n:vec3f)->f32 {
    let rest=1.-cam.envP;
    if(!(rest>0.)) {return 0.;}
    let count=cam.lights;
    let distMass=cam.distantMass;let finMass=cam.finiteMass;
    var wSumRaw=0.;var wTarget=0.;
    var live=0u;
    for(var k=0u;k<count;k++) {
        let wt=smallLightWeight(k,p,n);
        if(wt>0.) {
            wSumRaw+=wt;live+=1u;
            if(cam.lamp[k].id==targetId) {wTarget=wt;}
        }
    }
    if(!(wTarget>0.) || live==0u || !(wSumRaw>0.) || !(finMass>0.)) {return 0.;}
    let allMass=distMass+finMass;
    if(!(allMass>0.)) {return 0.;}
    let pDistCond=select(0.,distMass/allMass,distMass>0.);
    let pf=1.-pDistCond;
    if(!(pf>0.)) {return 0.;}
    let pFinJoint=rest*pf;
    if(!(pFinJoint>0.)) {return 0.;}
    if(live==1u) {return pFinJoint;}
    let floorW=1.e-6*wSumRaw;
    let wSum=wSumRaw+f32(live)*floorW;
    let out=pFinJoint*((wTarget+floorW)/wSum);
    return select(0.,out,out>0.);
}
fn finiteLightPmf(id:u32,ltP:vec3f,ltN:vec3f)->f32 {
    if(cam.lightTree!=0u) {return ltPmf(id,ltP,ltN);}
    if(smallLightActive()) {return smallLightPmf(id,ltP,ltN);}
    return (1.-cam.envP)*objects[id].ny.w;
}
fn pickEmitter(ltP:vec3f,ltN:vec3f,choice:f32)->LightPick {
    if(cam.lightTree!=0u) {return ltSample(ltP,ltN,choice);}
    if(smallLightActive()) {return smallLightSample(ltP,ltN,choice);}
    var low=0u;var high=cam.lights-1u;
    while(low<high) {
        let mid=(low+high)/2u;
        if(objects[objects[mid].light].nz.w>choice) {high=mid;} else {low=mid+1u;}
    }
    let id=objects[low].light;
    return LightPick(id,(1.-cam.envP)*objects[id].ny.w);
}
fn uniformPanelPdf(m:Object,pick:f32,d:vec3f,dist:f32)->f32 {
    if(studioBackface(m,-d)) {return 0.;}
    return pick*sq(dist)/max(1.e-15,abs(dot(d,m.z.xyz))*m.nx.w);
}
fn panelPdf(id:u32,d:vec3f,dist:f32,ltP:vec3f,ltN:vec3f)->f32 {
    let m=objects[id];
    if(studioBackface(m,-d)) {return 0.;}
    return uniformPanelPdf(m,finiteLightPmf(id,ltP,ltN),d,dist);
}
fn pointFlux(m:Object,outgoing:vec3f,d2:f32)->vec3f {
    var cone=1.;
    if(m.cone.y>=0.) {cone=smoothstep(m.cone.y,m.cone.x,dot(outgoing,m.z.xyz));}
    if(hasMaps && m.lamp.y>0.) {
        // Match IesProfile.to_map: theta from nadir (+z) in [0,pi] -> v, phi = atan2(y,x) -> u.
        let v=acos(clamp(dot(outgoing,m.z.xyz),-1.,1.))/pi;
        let lx=dot(outgoing,m.x.xyz);let ly=dot(outgoing,m.y.xyz);
        var u=0.;
        if(lx*lx+ly*ly>1.e-12) {
            let phi=atan2(ly,lx);
            u=phi/tau+select(0.,1.,phi<0.);
        }
        let index=u32(m.lamp.y);
        let info=texelAt(2u*((index&4095u)-1u));
        cone*=max(0.,bilinear(info.z,info.xy,vec2f(u,v),index>>12u).x);
    }
    return m.emit.xyz*(cone/(m.cone.z+d2));
}
fn emitted(id:u32,p:vec3f,dir:vec3f)->vec3f {
    let m=objects[id];
    if(studioBackface(m,dir)) {return vec3f(0);}
    if(hasStar && m.finish.w==4.) {return continuum(m,unit(p-m.offset.xyz),dir);}
    if(m.finish.w==3. || m.finish.w==7.) {
        let q=p-m.offset.xyz;
        return m.emit.xyz*sq(cos(pi*dot(m.nx.xyz,q))*cos(pi*dot(m.ny.xyz,q)));
    }
    if(m.finish.w==5.) {
        let z=dot(m.z.xyz,dir);
        if(z<=m.cone.y) {return vec3f(0);}
        var k=smoothstep(m.cone.y,m.cone.x,z);
        let x=dot(unit(m.x.xyz),dir)/z;let y=dot(unit(m.y.xyz),dir)/z;
        if(m.cone.z>0.) {let e=min(.012,m.cone.z*.1);k*=1.-smoothstep(m.cone.z-e,m.cone.z,abs(x));}
        if(m.cone.w>0.) {let e=min(.012,m.cone.w*.1);k*=1.-smoothstep(m.cone.w-e,m.cone.w,abs(y));}
        if(hasMaps && m.lamp.y!=0.) {
            let radius=sqrt(1.-sq(m.cone.y))/m.cone.y;
            let uv=.5+vec2f(x,-y)*(.5/radius);
            let index=u32(m.lamp.y);
            let info=texelAt(2u*((index&4095u)-1u));
            k*=bilinear(info.z,info.xy,uv,index>>12u).x;
        }
        return m.emit.xyz*k;
    }
    return m.emit.xyz;
}
// A direction to a point light with a radius: uniform over the cap it shows from outside,
// uniform over its surface from inside. Mirrors pt_sample_point_sphere. No gain: no light.
struct Ball { d:vec3f, dist:f32, gain:f32, }
fn towardBall(to:vec3f,r:f32,a:f32,b:f32)->Ball {
    let d2=dot(to,to);
    let r2=r*r;
    if(d2>r2) {
        let s2=saturate(r2/d2);
        let h=s2/(1.+sqrt(max(0.,1.-s2)));
        let k=a*h;
        let d=basis(to*inverseSqrt(d2))*vec3f(disk(b,max(0.,k*(2.-k))),1.-k);
        let along=dot(to,d);let lateral=to-along*d;
        return Ball(d,max(0.,along-sqrt(max(0.,r2-dot(lateral,lateral)))),2./(2.-h));
    }
    let z=1.-2.*a;
    let delta=to+r*vec3f(disk(b,max(0.,1.-z*z)),z);
    let sd2=dot(delta,delta);
    if(sd2<=1.e-12) {return Ball(vec3f(0),0.,0.);}
    let dist=sqrt(sd2);
    return Ball(delta/dist,dist,1.);
}
fn propose(p:vec3f,ltP:vec3f,ltN:vec3f,a:f32,b:f32,u:f32,last:bool,pilot:bool)->Light {
    var low=0u;
    if(u<cam.envP || cam.envP==1.) {
        var end=cam.skySize.x*cam.skySize.y;
        while(low+1u<end) {
            let mid=(low+end)/2u;
            if(cell(mid).w<=a) {low=mid;} else {end=mid;}
        }
        let c0=cell(low).w;let span=cell(low+1u).w-c0;
        var t=(a-c0)/max(1.e-20,span);
        if(domeLinear()) {if(span>0.) {t=saturate((a-c0)/span);} else {t=0.;}}
        let fx=(f32(low%cam.skySize.x)+t)/f32(cam.skySize.x);
        let phi=tau*(.5-fx)+cam.env.z;
        let k=pi/f32(cam.skySize.y);let y=f32(low/cam.skySize.x);
        let mu=mix(cos(k*y),cos(k*(y+1.)),b);
        let r=sqrt(saturate(1.-mu*mu));
        var light=skyCell(low,vec3f(r*sin(phi),mu,r*cos(phi)));
        if(domeLinear()) {light.power=domeBilinear(fx,acos(clamp(mu,-1.,1.))/pi)*cam.env.y;}
        return light;
    }
    if(cam.lights==0u) {return Light();}
    let choice=(u-cam.envP)/(1.-cam.envP);
    let chosen=pickEmitter(ltP,ltN,choice);
    if(chosen.id==none) {return Light();}
    let id=chosen.id;
    let pick=chosen.pmf;
    let m=objects[id];
    if(hasStar && m.finish.w==4.) {
        let to=m.offset.xyz-p;
        var height=cap(m,to);
        if(last) {height=min(m.lamp.w,height);}
        let k=a*height;
        let d=basis(unit(to))*vec3f(disk(b,k*(2.-k)),1.-k);
        let along=dot(to,d);let lateral=to-along*d;
        let dist=along-sqrt(max(0.,sq(m.x.x)-dot(lateral,lateral)));
        let pdf=pick/max(1.e-20,tau*height);
        return Light(d,dist,continuum(m,unit(p+dist*d-m.offset.xyz),-d),pdf,false,id,0u,1.,lampGroup(m));
    }
    if(m.finish.w==8.) {
        let to=m.offset.xyz-p;
        let d2=dot(to,to);
        let r=m.lamp.z;
        var d=vec3f(0);var dist=0.;var gain=1.;
        if(r>0.) {
            let ball=towardBall(to,r,a,b);
            if(ball.gain==0.) {return Light();}
            d=ball.d;dist=ball.dist;gain=ball.gain;
        } else {
            if(d2<=0.) {return Light();}
            dist=sqrt(d2);
            d=to/dist;
        }
        return Light(d,dist,pointFlux(m,-d,d2)*gain,pick,true,none,u32(m.cone.w),m.lamp.w,lampGroup(m));
    }
    if(m.finish.w==6.) {
        let c=m.cone.x;
        if(c>=1.) {return Light(-m.z.xyz,far,m.emit.xyz,pick,true,none,0u,1.,lampGroup(m));}
        let z=1.-a*(1.-c);
        let d=basis(-m.z.xyz)*vec3f(disk(b,1.-z*z),z);
        let pdf=1./(tau*(1.-c));
        return Light(d,far,m.emit.xyz*(2./(1.+c))*pdf,pick*pdf,false,none,0u,1.,lampGroup(m));
    }
    let point=portalDraw(m,p,a,b);
    let q=point.xyz;
    let length0=length(q-p);
    if(length0<1.e-8) {return Light();}
    let d=(q-p)/length0;
    // Keep a partly closed projector selectable for neighbours.
    var power=emitted(id,q,-d);
    if(pilot && m.finish.w==5.) {power=mix(power,m.emit.xyz,.5);}
    return Light(d,length0,power,uniformPanelPdf(m,pick,d,length0)*point.w,lampHiddenField(m),none,lampIgnore(m),lampSpecScale(m),lampGroup(m));
}
struct Split { total:vec3f, diff:vec3f, lamp:u32, }
struct Candidate { p:vec3f, d:vec3f, flux:vec3f, diff:vec3f, distance:f32, star:u32, skip:u32, misW:f32, diffW:f32, lamp:u32, }
fn importance(flux:vec3f)->f32 {return (flux.x+flux.y+flux.z)*(1./3.);}
fn evaluateCandidate(s:Surface,l:Closure,u:vec3f,last:bool,pilot:bool)->Candidate {
    // Keep one query point across translucent-sheet flips so NEE and BSDF-hit
    // MIS evaluate the exact same selection PMF.
    let ltP=select(surfOffset(s,s.geometric),s.point,hasFiber && l.fiber);
    let ltN=select(vec3f(0),lightPickNormal(s,l),cam.lightTree!=0u || smallLightActive());
    var p=ltP;
    var light:Light;
    for(var side=0u;side<2u;side++) {
        light=propose(p,ltP,ltN,u.x,u.y,u.z,last,pilot);
        if(side==1u || !(l.through>0. && dot(light.d,s.axes[2])<0.)) {break;}
        p=surfOffset(s,-s.geometric);
    }
    if(light.pdf<=0. || peak(light.power)<=0.) {return Candidate();}
    if(hasFiber && l.fiber) {p=fiberOrigin(s,light.d);}
    var e=evaluate(l,light.d,s.axes);
    e.spec*=light.specularScale;
    var probeW=0.;
    if(hasGrid && cam.cells!=0u) {probeW=probeWeight(s.point,s.axes[2]);}
    if(probeW>0. && u.z<cam.envP) {e.matte*=1.-probeW;}
    let w=select(balance(light.pdf,e.pdf),1.,last || light.delta);
    var dw=w;
    var flux=light.power*((w/light.pdf)*(e.matte+e.spec));
    var diff=light.power*((w/light.pdf)*e.matte);
    if(probeW>0. && u.z>=cam.envP && !last && !light.delta) {
        dw=mix(w,1.,probeW);
        diff=light.power*((dw/light.pdf)*e.matte);
        flux=light.power*((dw*e.matte+w*e.spec)/light.pdf);
    }
    return Candidate(p,light.d,flux,diff,light.length,light.star,light.skip,w,dw,light.lamp);
}
fn candidate(s:Surface,l:Closure,u:vec3f,last:bool)->Candidate {
    return evaluateCandidate(s,l,u,last,false);
}
fn connect(pick:Candidate,scale:f32,time:f32,key:u32,s:Surface,l:Closure)->Split {
    if(peak(pick.flux)<=0.) {return Split();}
    let ray=Ray(pick.p,pick.d);
    var start=0.;
    if(hasFiber && l.fiber) {start=fiberExit(s,l.id,ray,time,pick.distance,2u);}
    let star=select(none,pick.star,hasStar);
    let hit=visibilitySkipped(ray,pick.distance,time,start,pick.skip,star,Murk(none,1.,8.,key));
    var vis=hit.tau;
    let skipped=hit.skipped;
    if(peak(vis)<=0.) {return Split();}
    if(hasStar && pick.star!=none) {
        vis*=coronaT(objects[pick.star],ray,hit.t,key+4u);
        if(peak(vis)<=0.) {return Split();}
    }
    var flux=pick.flux;
    var diff=pick.diff;
    // A BSDF continuation ray stops on an ignored shadow_group occluder, so NEE owns the full weight.
    if(skipped) {
        if(pick.diffW==pick.misW) {
            if(pick.misW>1.e-12 && pick.misW<1.) {
                flux/=pick.misW;
                diff/=pick.misW;
            }
        } else {
            var spec=flux-diff;
            if(pick.diffW>1.e-12 && pick.diffW<1.) {diff/=pick.diffW;}
            if(pick.misW>1.e-12 && pick.misW<1.) {spec/=pick.misW;}
            flux=diff+spec;
        }
    }
    vis*=dimming(pick.p,pick.d,pick.distance,key,false);
    if(hasFire) {vis*=soot(ray,pick.distance,time,random01(key+47u));}
    return Split(vis*flux*scale,vis*diff*scale,pick.lamp);
}
