// Medium3D: the delta and ratio tracking of medium_walk.h, with its random
// keys. Compiled only into scenes that have a medium. volume.c packs, from
// cam.coal on, two vectors per empty box, eight per medium, and the brick
// maxima. All volumes share one texture, stacked along z.
const hasVolume=true;
@group(0) @binding(9) var volumes:texture_3d<f32>;
@group(0) @binding(10) var volumeTap:sampler;
struct Medium {
    center:vec3f, scatter:f32, extent:vec3f, majorant:f32,
    base:vec3f, emission:f32, absorb:vec3f, g:f32, glow:vec3f, back:f32,
    size:vec3f, share:f32, layer:f32, bricks:u32, steps:u32, scatters:u32,
    lit:bool, frost:f32,
}
struct Stretch { id:u32, near:f32, far:f32, }
struct Bricks {
    cell:vec3i, stride:vec3i, last:vec3i, next:vec3f, delta:vec3f,
    t:f32, end:f32, rate:f32, budget:f32,
}
struct Tissue { s:f32, a:vec3f, e:vec3f, }
struct Phase { d:vec3f, g:f32, back:f32, share:f32, sealed:bool, }

// 1-based, as in MatExt; bits 12..22 of the draw mask.
fn mediumId(obj:u32)->u32 {return (objects[obj].mask>>12u)&0x7ffu;}
fn mediumOf(obj:u32)->Medium {
    let k=cam.coal+2u*cam.clusters+8u*(mediumId(obj)-1u);
    let a=aux[k];let b=aux[k+1u];let c=aux[k+2u];let d=aux[k+3u];
    let e=aux[k+4u];let f=aux[k+5u];let g=aux[k+6u];let h=aux[k+7u];
    return Medium(a.xyz,a.w,b.xyz,b.w,c.xyz,c.w,d.xyz,d.w,e.xyz,e.w,
                  f.xyz,f.w,g.x,u32(g.y),u32(g.z),u32(g.w),h.x>0.,h.y);
}
// The innermost empty box around the ray at `at`, or the next one, up to
// where another box takes over.
fn nextStretch(r:Ray,mask:u32,time:f32,first:f32,end:f32)->Stretch {
    var at=first;
    for(var pass0=0u;pass0<2u;pass0++) {
        if(!(end>at)) {break;}
        var found=none;var enter=-1.;var leave=end;var next=end;
        for(var k=0u;k<cam.clusters;k++) {
            let low=aux[cam.coal+2u*k];let high=aux[cam.coal+2u*k+1u].xyz;
            let id=u32(low.w);
            if(mask==1u && (u32(objects[id].offset.w)&1u)==0u) {continue;}
            let q=pose(id,time);
            let o=(r.o-q.origin)*q.dual;let d=r.d*q.dual;
            let flat0=abs(d)<vec3f(1.e-12);
            if(any(flat0 & ((o<=low.xyz) | (o>=high)))) {continue;}
            let inv=1./select(d,vec3f(1),flat0);
            let a=(low.xyz-o)*inv;let b=(high-o)*inv;
            let t0=select(min(a,b),vec3f(0),flat0);
            let t1=select(max(a,b),vec3f(end),flat0);
            let s0=max(0.,peak(t0));
            let s1=min(end,min(t1.x,min(t1.y,t1.z)));
            if(!(s1>s0) || s1<=at) {continue;}
            if(s0<=at) {
                if(found==none || s0>=enter) {found=id;enter=s0;leave=s1;}
            } else {next=min(next,s0);}
        }
        if(found!=none) {
            let stop=min(leave,next);
            if(!(stop>at)) {break;}
            return Stretch(found,at,stop);
        }
        if(!(next<end)) {break;}
        at=next;
    }
    return Stretch(none,end,end);
}
fn mediumAt(m:Medium,p:vec3f)->Tissue {
    let uvw=saturate((p-m.center)/(2.*max(m.extent,vec3f(1.e-6)))+.5);
    let q=clamp(uvw*m.size,vec3f(.5),m.size-.5)+vec3f(0,0,m.layer);
    let v=max(textureSampleLevel(volumes,volumeTap,q/cam.domain.xyz,0.),vec4f(0));
    let k=saturate(v.w);
    return Tissue(v.x*k*m.scatter,m.base+v.y*k*m.absorb,v.z*k*m.emission*m.glow);
}
fn bricksAlong(m:Medium,o:vec3f,d:vec3f,reach:f32,steps:u32)->Bricks {
    let high=(vec3i(m.size)-1)/8;
    let inv=.5/max(m.extent,vec3f(1.e-6));
    let scale=m.size*.125;
    let org=((o-m.center)*inv+.5)*scale;
    let slope=d*inv*scale;
    let ahead=slope>vec3f(0);
    let cell=vec3i(clamp(org,vec3f(0),vec3f(high)));
    let last=select(vec3i(0),high,ahead);
    let still=slope==vec3f(0);
    let inverse=1./select(slope,vec3f(1),still);
    let face0=vec3f(cell)+select(vec3f(0),vec3f(1),ahead);
    let next=select(max((face0-org)*inverse,vec3f(0)),vec3f(far),still | (cell==last));
    return Bricks(cell,select(vec3i(-1),vec3i(1),ahead),last,next,abs(inverse),
                  0.,0.,0.,.25*f32(steps)/max(reach,1.e-4));
}
// Moves to the next tentative collision; false once the ray leaves `reach`.
fn collide(b:ptr<function,Bricks>,m:Medium,reach:f32,least:f32,scale:f32,rate:f32,
           glowing:bool,key:ptr<function,u32>)->bool {
    *key=hash32(*key+0x9e3779b9u);
    var left=-log(1.-number(*key));
    let grid=vec3u((vec3i(m.size)-1)/8)+1u;
    while(left>=((*b).end-(*b).t)*(*b).rate) {
        if((*b).end>=reach) {return false;}
        left=max(0.,left-((*b).end-(*b).t)*(*b).rate);
        (*b).t=(*b).end;
        let c=vec3u((*b).cell);
        let upper=aux[cam.coal+m.bricks+(c.z*grid.y+c.y)*grid.x+c.x];
        let k=saturate(upper.w);
        let scatter=upper.x*k*m.scatter*scale;
        let bound0=scatter+peak(m.base+upper.y*k*m.absorb);
        var fast=max(1.002*bound0,min(rate*bound0,(*b).budget));
        if(glowing && upper.z*k>0.) {fast=max(fast,(*b).budget);}
        (*b).rate=select(0.,max(min(fast,max(m.majorant,1.e-6)),select(0.,least,scatter>0.)),fast>0.);
        (*b).end=min(min((*b).next.x,min((*b).next.y,(*b).next.z)),reach);
        let step=(*b).next<=vec3f((*b).end);
        (*b).cell+=select(vec3i(0),(*b).stride,step);
        let onward=select((*b).next+(*b).delta,vec3f(far),(*b).cell==(*b).last);
        (*b).next=select((*b).next,onward,step);
    }
    if(!((*b).rate>0.)) {return false;}
    (*b).t=min((*b).end,(*b).t+left/(*b).rate);
    return (*b).t<reach;
}
fn volumeKey(p:vec3f,step:u32,seed:u32)->u32 {
    let u=bitcast<vec3u>(p);
    return hash32(u.x^(u.y*0x9e3779b9u)^(u.z*0x85ebca6bu)^(step*0x27d4eb2fu)^seed);
}
// What a shadow ray keeps over `span`: in the solid `owner`, or in every
// empty box on the way without one.
fn volumeShadow(r:Ray,span:vec2f,time:f32,owner:u32,step:u32,murk:Murk)->vec3f {
    var trans=vec3f(1);
    if(!(span.y>span.x)) {return trans;}
    if(owner!=none && mediumId(owner)==0u) {return exp(-objects[owner].medium.xyz*(span.y-span.x));}
    var at=span.x;
    for(var k=0u;k<16u;k++) {
        var part=Stretch(owner,span.x,span.y);
        if(owner==none) {
            if(hasHulls || cam.clusters==0u) {break;}
            part=nextStretch(r,2u,time,at,span.y);
            if(part.id==none) {break;}
        }
        let m=mediumOf(part.id);
        let own=part.id==murk.owner && (owner==none || (hasHulls && isHull(owner)));
        let scale=select(1.,murk.scale,own);
        let faint=select(.025,.05,own);
        let reach=part.far-part.near;
        let q=pose(part.id,time);
        let o=(r.o+part.near*r.d-q.origin)*q.dual;let d=r.d*q.dual;
        let steps=select(min(m.steps,256u),m.steps,m.lit);
        var key=volumeKey(r.o,step+k,murk.seed);
        var b=bricksAlong(m,o,d,reach,steps);
        for(var i=0u;i<steps;i++) {
            if(!collide(&b,m,reach,0.,scale,select(8.,murk.rate,own),false,&key)) {break;}
            let h=mediumAt(m,o+b.t*d);
            trans*=max(1.-(h.s*scale+h.a)/b.rate,vec3f(0));
            let best=peak(trans);
            if(best<=0.) {return vec3f(0);}
            if(best<faint) {
                key=hash32(key+0x6a09e667u);
                if((key&3u)!=0u) {return vec3f(0);}
                trans*=4.;
            }
        }
        if(owner!=none) {break;}
        at=part.far;
    }
    return trans;
}
fn lobe(mu:f32,g:f32)->f32 {
    let d=max(1.e-6,1.+g*g-2.*g*clamp(mu,-1.,1.));
    return (1.-g*g)*(.25/pi)/(d*sqrt(d));
}
fn phaseValue(m:Phase,l:vec3f)->f32 {
    let mu=dot(m.d,l);
    return mix(lobe(mu,m.g),lobe(mu,-m.back),m.share);
}
fn phaseSample(m:Phase,u:vec3f)->vec3f {
    let g=select(m.g,-m.back,u.z<m.share);
    var mu=2.*u.x-1.;
    if(abs(g)>=.001) {mu=(1.+g*g-sq((1.-g*g)/(1.-g+2.*g*u.x)))/(2.*g);}
    return unit(basis(m.d)*vec3f(disk(u.y,saturate(1.-mu*mu)),mu));
}
// After six scatterings, trade the lobe for an isotropic one of equal reach.
fn similar(m:Phase,scatters:u32)->f32 {
    if(scatters<6u) {return 1.;}
    let g=(1.-m.share)*m.g-m.share*m.back;
    return select(1.,max(1.-g,.05),g>.05);
}
// Tallies the light times `scale`.
fn volumeLight(p:vec3f,m:Phase,u:vec3f,time:f32,murk:Murk,scale:vec3f)->vec3f {
    if(cam.lights==0u && cam.envP<=0.) {return vec3f(0);}
    let light=propose(p,p,vec3f(0),u.x,u.y,u.z,false,false);
    if(!(light.pdf>0.) || peak(light.power)<=0. || (m.sealed && !light.delta)) {return vec3f(0);}
    let f=phaseValue(m,light.d);
    if(!(f>0.)) {return vec3f(0);}
    var share=select(balance(light.pdf,f),1.,light.delta);
    let ray=Ray(p,light.d);
    let seen=visibilitySkipped(ray,light.length,time,0.,light.skip,none,murk);
    var trans=seen.tau;
    if(peak(trans)<=0.) {return vec3f(0);}
    if(seen.skipped && share>1.e-12) {share=1.;}
    if(hasStar && light.star!=none) {trans*=coronaT(objects[light.star],ray,light.length,murk.seed+4u);}
    trans*=attenuation(p,light.d,light.length,murk.seed+3u);
    let power=trans*light.power*(f*share/light.pdf);
    tally(light.lamp,scale*power);
    return power;
}
fn eyeFog(v:ptr<function,VolumePath>,dist:f32,op:f32)->vec4f {
    let r=(*v).r;
    return analyticFog(r.o-(*v).gone*r.d,r.d,(*v).gone+dist,0.,op);
}
fn volumeVeil(v:ptr<function,VolumePath>,dist:f32) {
    let fog=eyeFog(v,dist,(*v).fogOp);
    if(fog.w<=0.) {return;}
    let add=(*v).weight*(fog.w*fog.xyz);
    (*v).sum+=add;
    tally(0u,add);
    if((*v).mask==1u) {(*v).veil+=add;}
    (*v).weight*=1.-fog.w;
    (*v).fogOp=min(cam.fog1.w,(*v).fogOp+(1.-(*v).fogOp)*fog.w);
}
// The way to the surface at `reach`: through the solid `owner`, or through
// the empty boxes in the open. Sets `event` when the path scatters or ends.
fn walkVolume(v:ptr<function,VolumePath>,owner:u32,reach:f32,time:f32,n:Net,key:u32,
              first:bool,terminal:bool) {
    let rkey=hash32(n.seed+key+0x9e3779b9u*n.sample);
    let mask=(*v).mask;
    let hazy=hasLocal && first && cam.fog0.x>0.;
    var at=0.;
    for(var part0=0u;part0<16u;part0++) {
        var part=Stretch(owner,0.,reach);
        if(owner==none) {
            part=nextStretch((*v).r,mask,time,at,reach);
            if(part.id==none) {return;}
        }
        let m=mediumOf(part.id);
        let box=objects[part.id];
        let dir=(*v).r.d;
        let org=(*v).r.o+part.near*dir;
        let wkey=select(hash32(rkey^(part0*0x9e3779b9u)^0x51a7c3e5u),rkey^0x51a7c3e5u,part0==0u);
        let base=Phase(dir,m.g,m.back,m.share,box.medium.w!=1. && (u32(box.offset.w)&512u)!=0u);
        var phase=base;
        let lit=m.lit && cam.cells==0u;
        let gather=lit && !terminal && first && mask==1u;
        let similarity=!gather && box.medium.w==1. && m.emission<=0.;
        var scale=1.;
        if(similarity) {scale=similar(base,(*v).scatters);}
        if(scale<1.) {phase.g=0.;phase.back=0.;phase.share=0.;}
        let q=pose(part.id,time);
        let o=(org-q.origin)*q.dual;let d=dir*q.dual;

        // Choose where to scatter; `gather` also picks where to sample a light.
        let span=part.far-part.near;
        var walk=wkey;
        var b=bricksAlong(m,o,d,span,m.steps);
        let emit=m.emission>0.;
        let many=gather || terminal || emit;
        if(!many) {b.budget=0.;}
        let dim=1.e-3*peak((*v).weight);
        let least=select(0.,min(16./max(span,1.e-4),b.budget),gather);
        var stop=-1.;var eye=(*v).weight;var picked=vec3f(0);var total=0.;var spot=0.;
        var lost=vec3f(0);var glow=vec3f(0);var middle=0.;var heft=0.;
        for(var i=0u;i<m.steps;i++) {
            if(!collide(&b,m,span,least,scale,select(1.,8.,many),emit,&walk)) {break;}
            var h=mediumAt(m,o+b.t*d);
            h.s*=scale;
            if(gather) {
                let piece=eye*(h.s/b.rate);
                let amount=peak(piece);
                if(amount>0.) {
                    walk=hash32(walk+0x2545f491u);
                    total+=amount;
                    if(number(walk)*total<amount) {picked=piece/amount;spot=b.t;}
                }
                eye*=max(1.-(h.s+h.a)/b.rate,vec3f(0));
                if(stop>=0.) {
                    if(peak(eye)<=dim) {
                        walk=hash32(walk+0x6a09e667u);
                        if((walk>>31u)!=0u) {break;}
                        eye*=2.;
                    }
                    continue;
                }
            }
            if(emit) {
                let add=(*v).weight*(h.e/b.rate);
                if(hazy) {glow+=add;middle+=b.t*peak(add);heft+=peak(add);}
                else {(*v).sum+=add;tally(lampGroup(box),add);}
            }
            if(!terminal) {
                walk=hash32(walk+0x85ebca6bu);
                if(number(walk)<saturate(h.s/b.rate)) {
                    stop=b.t;
                    if(gather) {continue;}
                    break;
                }
            }
            var loss=vec3f(1);
            if(terminal) {loss=(h.s+h.a)/b.rate;}
            else if(b.rate>h.s) {loss=h.a/(b.rate-h.s);}
            let keep=max(1.-loss,vec3f(0));
            if(hazy) {
                let gone=(*v).weight*(1.-keep);
                lost+=gone;middle+=b.t*peak(gone);heft+=peak(gone);
            }
            (*v).weight*=keep;
            if(peak((*v).weight)<=0.) {break;}
        }

        if(hazy && heft>0.) {
            // Dark smoke hides the haze behind it, never the haze in front.
            let fog=eyeFog(v,part.near+middle/heft,0.);
            let add=lost*(fog.w*fog.xyz);
            (*v).sum+=add+glow*(1.-fog.w);
            tally(0u,add);
            tally(lampGroup(box),glow*(1.-fog.w));
            if(mask==1u) {(*v).veil+=add;}
        }
        if(stop>=0. && !gather && hazy) {volumeVeil(v,part.near+stop);}
        let next=min((*v).scatters+1u,max(m.scatters,(*v).scatters));
        let chosen=total>0.;
        if(chosen || (stop>=0. && lit && !gather)) {
            var u=vec3f(random01(wkey^0x1b873593u),random01(wkey^0x85ebca6bu),random01(wkey^0xc2b2ae35u));
            if(part0==0u) {u=vec3f(draw(n,key+5u),draw(n,key+6u),draw(n,key+7u));}
            var power=(*v).weight;
            var where0=stop;
            var murk=Murk(part.id,1.,2.,hash32(wkey^0x7f4a7c15u));
            if(chosen) {
                power=total*picked;
                if(hazy) {power*=1.-eyeFog(v,part.near+spot,0.).w;}
                where0=spot;
                murk.rate=8.;
            } else if(similarity) {murk.scale=similar(base,next);}
            (*v).sum+=power*volumeLight(org+where0*dir,phase,u,time,murk,power);
        }
        if(stop<0.) {
            if(owner!=none) {return;}
            at=part.far;
            continue;
        }

        if(gather && hazy) {volumeVeil(v,part.near+stop);}
        (*v).width+=(part.near+stop)*(*v).spread;
        (*v).spread=max((*v).spread,.35);
        if(cam.tuning.w>0.) {(*v).minAlpha=filterGlossyAlpha((*v).minAlpha,.35,cam.tuning.w);}
        let out=phaseSample(phase,vec3f(draw(n,key+8u),draw(n,key+9u),draw(n,key+10u)));
        (*v).r=Ray(org+stop*dir,out);
        (*v).mask=4u;
        (*v).pdf=select(0.,phaseValue(phase,out),lit && !phase.sealed);
        (*v).event=1u;
        if((*v).scatters<m.scatters) {(*v).scatters++;(*v).maxDepth++;}
        if(lit) {
            let deep=(*v).scatters>=8u;
            let keep=min(1.,select(4.,1.,deep)*peak((*v).weight));
            var luck=0.;
            if(deep) {luck=random01(rkey^0xbe5466cfu);} else {luck=draw(n,key+11u);}
            if(luck>=keep) {(*v).event=2u;return;}
            (*v).weight/=keep;
        }
        return;
    }
}
// Dense tissue right under the surface dulls a clear skin.
fn volumeFrost(obj:u32,p:vec3f,facet:vec3f,time:f32)->f32 {
    if(mediumId(obj)==0u) {return 1.;}
    let m=mediumOf(obj);
    if(m.frost<=0.) {return 1.;}
    let q=pose(obj,time);
    let inward=facet*q.dual;
    let size=length(inward);
    var at=(p-q.origin)*q.dual;
    if(size>1.e-8) {at-=inward/size*(.012*min(m.extent.x,min(m.extent.y,m.extent.z)));}
    let most=max(m.majorant,1.e-6);
    return 1.-saturate(m.frost*smoothstep(.15*most,.9*most,mediumAt(m,at).s));
}
