// Closed finite panes are delta boundaries, not diffuse bounces. Split
// proven terminal reflections. Sample the remaining front, ghost, pass or
// internally reflected tail by the peak of each RGB throughput.
const paneImage=none-2u;
fn onFace(m:Object,p:vec3f)->bool {
    let q=p-m.offset.xyz;
    return abs(dot(q,m.nx.xyz))<.5 && abs(dot(q,m.ny.xyz))<.5;
}
fn clearShare(m:Object,p:vec3f,ci:f32,width:f32)->f32 {
    var amount=m.lamp.x;
    if(hasMaps && m.maps.z!=0.) {
        let q=p-m.offset.xyz;
        let uv=.5+vec2f(m.cone.w*dot(q,m.nx.xyz),-dot(q,m.ny.xyz));
        let size=width/max(.054,ci);
        let area=UV(uv,vec2f(size*length(m.nx.xyz),0),vec2f(0,size*length(m.ny.xyz)));
        amount*=textureMap(m.maps.z,false,area).x;
    }
    return exp(-amount/max(1.e-5,ci));
}
fn plate(id:u32,ci:f32)->vec3f {
    let m=objects[id];
    let ct=transmitted(ci,m.medium.w);
    var rho=vec3f(dielectric(ci,1./m.medium.w,ct));
    if(m.film.x>0.) {rho=reflectance(id,ci);}
    let beer=exp(-m.medium.xyz*(m.cone.x/max(1.e-6,ct)));
    return beer*(1.-rho)*(1.-rho)/max(vec3f(1.e-8),1.-rho*rho*beer*beer);
}
// The glass bodies a shadow ray is inside, the last one entered first. Four are enough: a ray
// is stopped at its ninth surface, so it never comes back out of a fifth. This is MediumStack
// without priorities, and without its loops: visibility is compiled into many places.
fn nestLeave(st:vec4u,id:u32)->vec4u {
    let y=st.x==id;let z=y||st.y==id;let w=z||st.z==id;let v=w||st.w==id;
    return vec4u(select(st.x,st.y,y),select(st.y,st.z,z),select(st.z,st.w,w),select(st.w,none,v));
}
// The ratio of refraction indices, 1 where the ray only leaves a body around the current one.
fn nestEta(st:vec4u,id:u32,ior:f32,leaves:bool)->f32 {
    let left=nestLeave(st,id).x;
    if(leaves && st.x!=none && st.x!=id) {return 1.;}
    let other=select(st.x,left,leaves);
    var n=1.;
    if(other!=none) {n=objects[other].medium.w;}
    return select(select(n/ior,ior/n,leaves),1.,n==ior);
}
// The medium a shadow ray starts in, how to track that one, and the key.
struct Murk { owner:u32, scale:f32, rate:f32, seed:u32, }
fn visibility(r:Ray,dist:f32,time:f32)->vec3f {
    return visibilityFrom(r,dist,time,0.,0u);
}
struct VisHit { tau:vec3f, skipped:bool, t:f32 }
fn visibilityFrom(r:Ray,dist:f32,time:f32,first:f32,skip:u32)->vec3f {
    return visibilitySkipped(r,dist,time,first,skip,none,Murk(none,1.,8.,0u)).tau;
}
// A light inside absorbing glass: the way from the last surface to that light.
fn lastStretch(owner:u32,t0:f32,t1:f32)->vec3f {
    if(!hasGlass || owner==none || t1>=.9e5) {return vec3f(1.);}
    return exp(-objects[owner].medium.xyz*max(0.,t1-t0));
}
// Mirrors pt_clear_shadow() in world.h: glass that splits colours anywhere turns it off.
fn autoClearShadow()->bool {
    return hasGlass && cam.dispersion==0u && cam.quality.z>0. && cam.history.y==0. &&
           cam.limits.x>0. && cam.reuse.z==0. && cam.quality.y>=4.;
}
// skipped is true when the ray stepped through an ignored shadow_group caster. With a star,
// the ray has to arrive at that star, and t is where it does.
fn visibilitySkipped(r:Ray,dist:f32,time:f32,first:f32,skip:u32,star:u32,murk:Murk)->VisHit {
    let toStar=hasStar && star!=none;
    let end=select(dist*(1.-1./262144.),far,toStar);
    var start=first;var trans=vec3f(1);var skipped=false;
    var solidEntry=first;var transHits=0u;
    var media=MediumStack();var over=false;var nest=vec4u(none);
    let ranked=hasPrio || hasVolume;
    if(hasVolume && murk.owner!=none && (hasHulls || objects[murk.owner].medium.w!=1.)) {mediumPush(&media,murk.owner);}
    else if(hasHulls) {media=hullsAround(r.o+first*r.d,2u,time);}
    var leg=murk;
    // A casing, transparent pane, or target star requires the nearest hit.
    let clearShadow=autoClearShadow();
    let casing=skip&255u;
    let mask=select(2u,nearestShadow,hasHulls || toStar || skip!=0u || clearShadow || ((hasPane || hasMatExt || hasSpheres) && cam.panes!=0u));
    for(var k=0u;k<32u;k++) {
        var h=Hit(end,vec2f(0),none,none);
        if(!(hasVolume && over)) {h=traverse(r,time,mask,start,end);}
        if(hasHulls && h.id!=none && isHull(h.id)) {
            let slack=max(1./524288.,h.t/262144.);
            let solid=traverse(r,time,nearestShadow|skipHulls,max(start,h.t-slack),min(end,h.t+slack));
            if(solid.id!=none && !(casing!=0u && objects[solid.id].finish.w==0. &&
                                   ((u32(objects[solid.id].offset.w)>>1u)&255u)==casing)) {h=solid;}
        }
        let there=toStar && h.id==star;
        let done=there || h.id==none;
        let stop=select(end,h.t,there);
        if(toStar && h.id==none) {return VisHit();}
        if(!hasVolume && done) {
            return VisHit(trans*lastStretch(select(nest.x,mediumTop(&media),ranked),solidEntry,stop),skipped,stop);
        }
        let m=objects[select(h.id,0u,hasVolume && h.id==none)];
        let own=casing!=0u && m.finish.w==0. && ((u32(m.offset.w)>>1u)&255u)==casing;
        let pane=hasPane && (m.finish.w==-6. || m.finish.w==-4.);
        let hull=hasHulls && h.id!=none && isHull(h.id);
        let thin=m.finish.w==0. && m.media.w>0.;
        let sheds=hasGlass && !hull && m.finish.w==0. && (u32(m.offset.w)&512u)!=0u && m.lamp.w>0.;
        let hitPrio=select(0u,objPrio(h.id),hasPrio && h.id!=none);
        let stacked=sheds && !thin && isDielectric(m,hitPrio);
        let tagged=sheds && m.medium.w>1.;
        let glass=hasGlass && m.medium.w>1. && (tagged || (clearShadow && m.optic.z==0.));
        // The one call: each inlines the three vertices of a moving mesh.
        var f:Face;
        if(h.id!=none && !own && !pane && (hull || (!thin && (stacked || glass)))) {
            if(hasSpheres && isSphereHit(h.id)) {
                var at=r.o+r.d*h.t;
                f.normal=sphereOutNormal(h.index,time,-r.d,&at);
                f.g=f.normal;
            } else {f=face(h,time);}
        }
        let facing=select(1.,-1.,hull && dot(f.g,f.normal)<0.)*dot(select(f.normal,f.g,hull),r.d);
        let leaves=!(facing<=0.);
        if(hasVolume) {
            // The top of the stack fills the way to each surface that lets
            // light in or out, and to the light.
            var owner=mediumTop(&media);
            var way=vec2f(solidEntry,stop);
            var fills=owner==none || (mediumId(owner)!=0u && stop<.9e5);
            if(!done) {
                fills=!own && (stacked || hull);
                if(fills) {
                    way.y=h.t;
                    if(owner==none && leaves) {owner=h.id;}
                } else if(!own && glass && m.finish.w==0. && !thin && leaves && mediumId(h.id)!=0u) {
                    fills=true;way=vec2f(start,h.t);owner=h.id;
                }
            }
            if(fills) {
                // The first way out of the hull that the light left from is part of its walk.
                if(hasHulls && k>0u) {leg.owner=none;}
                else if(hasHulls && !done && !(hull && leaves && h.id==owner)) {leg.owner=none;}
                trans*=volumeShadow(r,way,time,owner,k-select(0u,1u,hasHulls && k>0u && murk.owner!=none && isHull(murk.owner)),leg);
                if(peak(trans)<=0.) {return VisHit();}
            }
            if(done) {return VisHit(trans,skipped,stop);}
        }
        if(own) {
            // Step through this source's own casing only.
            skipped=true;
        } else if(hasCatcher && skip>255u && m.finish.w>0.) {
            // PtLampsPass: a lamp in front of another casts no shadow.
        } else if(pane) {
            let shell=m.finish.w==-6.;
            var ci=-dot(r.d,m.z.xyz);
            if(shell) {
                let b=pose(h.id,time).axis;
                ci=saturate(abs(dot(r.d,unit(cross(b[0],b[1])))));
            }
            if(shell || ci>0.) {
                let through=plate(h.id,ci);
                trans*=select(through,sqrt(through),shell);
                if(!shell && m.lamp.x>0.) {trans*=clearShare(m,r.o+h.t*r.d,ci,0.);}
            }
        } else if(hull) {
            let slack=max(1./524288.,h.t/262144.);
            solidEntry=h.t;
            if(k==0u && leaves && h.id==murk.owner) {
                // Out of the volume that the light left from: which others is the ray in?
                solidEntry+=slack;
                media=hullsAround(r.o+solidEntry*r.d,2u,time);
                mediumRemove(&media,h.id);
            } else {
                crossHullShadow(h.id,!leaves,r,vec2f(max(start,h.t-slack),min(end,h.t+slack)),time,casing,&media);
            }
        } else if(stacked) {
            // Follow the same stack as the path, in light.c's order.
            var hidden=leaves && nest.x!=none && nest.x!=h.id;
            var eta=1.;
            if(ranked) {
                hidden=mediumFalseBoundary(&media,h.id,hitPrio,!leaves);
                if(!hidden) {eta=mediumEta(&media,h.id,hitPrio,m.medium.w,!leaves,0.);}
            } else {eta=nestEta(nest,h.id,m.medium.w,leaves);}
            if(abs(eta-1.)>=1.e-4) {
                transHits+=1u;
                if(transHits>8u) {return VisHit();}
                let f0=sq((eta-1.)/(eta+1.));
                let omc=1.-saturate(abs(dot(f.g,r.d)));
                trans*=1.-min(f0+(1.-f0)*sq(sq(omc))*omc,.92);
            }
            var owner=nest.x;
            if(ranked) {owner=mediumTop(&media);}
            if(owner==none && leaves) {owner=h.id;}
            if(!hasVolume && owner!=none) {trans*=exp(-objects[owner].medium.xyz*max(0.,h.t-solidEntry));}
            if(ranked) {mediumStep(&media,h.id,!leaves);}
            else if(leaves) {nest=nestLeave(nest,h.id);}
            else if(all(nest!=vec4u(h.id))) {nest=vec4u(h.id,nest.xyz);}
            if(leaves && !hidden) {
                trans*=m.lamp.w;
                if(peak(m.medium.xyz)<=0. && !(hasVolume && mediumId(h.id)!=0u)) {trans*=m.base.xyz;}
            }
            solidEntry=h.t;
            if(peak(trans)<=0.) {return VisHit();}
        } else if(glass) {
            if(tagged) {
                transHits+=1u;
                if(transHits>8u) {return VisHit();}
            }
            let f0=sq((m.medium.w-1.)/(m.medium.w+1.));
            if(thin) {
                if(m.lamp.w<=0.) {return VisHit();}
                var R=vec3f(f0);
                if(m.film.x>0.) {R=reflectance(h.id,1.);}
                R*=saturate(m.surface.z);
                let T=exp(-m.medium.xyz*m.media.w);
                let omR=vec3f(1.)-R;
                trans*=((omR*omR)*T/max(vec3f(1.)-(R*R)*(T*T),vec3f(1.e-6)))*m.lamp.w;
            } else {
                // Clear glass that lets light through is stacked above.
                let path=max(0.,h.t-start);
                trans*=1.-f0;
                if(hasVolume && leaves && mediumTop(&media)==h.id) {mediumRemove(&media,h.id);solidEntry=h.t;}
                if(leaves && !(hasVolume && mediumId(h.id)!=0u)) {
                    if(peak(m.medium.xyz)>0.) {trans*=exp(-m.medium.xyz*path);}
                    else {trans*=m.base.xyz;}
                }
            }
        } else if(hasMatExt && m.finish.w==0. && m.medium.w<=1.) {
            let sheer=meSheer(h.id);
            if(sheer==0u) {break;}
            let gap=meSheerHit(h,sheer,r.d,time).w;
            if(gap<=0.) {return VisHit();}
            trans*=gap;
            if(peak(trans)<1.e-6) {return VisHit();}
        } else {break;}
        start=h.t+max(1./524288.,h.t/262144.);
        if(start>=end) {
            if(toStar) {return VisHit();}
            if(!hasVolume) {
                return VisHit(trans*lastStretch(select(nest.x,mediumTop(&media),ranked),solidEntry,end),skipped,end);
            }
            over=true;
        }
    }
    return VisHit();
}
fn dust(p:vec3f,n:vec3f,thick:f32,time:f32,u:vec2f)->vec3f {
    var sum=vec3f(0);
    for(var j=0u;j<cam.lights;j++) {
        let id=objects[j].light;
        let m=objects[id];
        if(m.lamp.x<=0. || m.finish.w==4. || m.finish.w==6.) {continue;}
        let isPoint=m.finish.w==8.;
        var at=m.offset.xyz;
        if(!isPoint) {at+=(u.x-.5)*m.x.xyz+(u.y-.5)*m.y.xyz;}
        let start=select(offset(p-thick*n,-n),offset(p,n),dot(at-p,n)>0.);
        let delta=at-start;
        let d2=dot(delta,delta);
        if(d2<=1.e-12) {continue;}
        let dist=sqrt(d2);
        let d=delta/dist;
        var flux=vec3f(0);
        if(isPoint) {flux=pointFlux(m,-d,d2);}
        else {flux=emitted(id,at,-d)*min(tau,abs(dot(m.z.xyz,d))*m.nx.w/d2);}
        if(peak(flux)>0.) {sum+=visibilityFrom(Ray(start,d),dist,time,0.,lampIgnore(m))*flux*m.lamp.x;}
    }
    return sum*(.25/pi);
}
// W records that the segment ends at an emitter or the visible sky. A
// completely black terminal is distinct from a path needing continuation.
// Tallies the light times `scale`.
fn terminal(r:Ray,hit:Hit,time:f32,sky:bool,width:f32,scale:vec3f)->vec4f {
    if(hit.id==none) {
        if(!sky) {return vec4f(0);}
        return vec4f(escape(r.d,0.,none,false,scale),1);
    }
    let m=objects[hit.id];
    if(hasMaps && m.finish.w==-3. && m.pbr.y!=0.) {
        if(studioBackface(m,-r.d)) {return vec4f(0,0,0,1);}
        let glow=panelGlow(hit,r,time,width)*lampSpecScale(m);
        tally(lampGroup(m),scale*glow);
        return vec4f(glow,1);
    }
    if(m.finish.w==4. || !(m.finish.w>0. || (m.medium.w<=1. && m.pbr.y==0. && peak(m.emit.xyz)>0.))) {
        return vec4f(0);
    }
    let light=emitted(hit.id,r.o+r.d*hit.t,-r.d)*lampSpecScale(m);
    tally(lampGroup(m),scale*light);
    return vec4f(light,1);
}
fn paneLight(r:Ray,time:f32,pitch:f32,walked:f32)->vec4f {
    if(hasFire || (hasLocal && cam.mists!=0u) || (hasVolume && cam.clusters!=0u)) {return vec4f(0);}
    let hit=intersect(r,time,4u,far);
    if(hasLocal && hit.id!=none && cam.fog0.x>0.) {return vec4f(0);}
    let light=terminal(r,hit,time,true,pitch*(walked+hit.t),vec3f(0));
    let trans=attenuationWorld(r.o,r.d,hit.t,hash32(u32(time*16777216.)));
    return vec4f(light.xyz*trans,light.w);
}
fn ripple(m:Object,incident:vec3f,norm:vec3f,a:f32,b:f32)->vec3f {
    let k=sqrt(1.-.94*abs(m.optic.x));
    let slope=disk(b,-2.*log(a))*m.cone.z*select(vec2f(1./k,k),vec2f(k,1./k),m.optic.x<0.);
    let x=unit(m.x.xyz);
    var delta=slope.x*x+slope.y*cross(norm,x);
    delta*=min(1.,-.45*dot(incident,norm)/max(1.e-8,length(delta)));
    return reflect(incident,unit(norm+delta));
}
struct Segment { r:Ray, h:Hit, mask:u32, weight:vec3f, sum:vec3f, pdf:f32, vol:vec3f, }
fn panes(start:Segment,time:f32,n:Net,depth:u32,pitch:f32,share:vec3f,exterior:bool,fogDist:f32,fogOp:f32)->Segment {
    var walked=0.;var s=start;
    for(var i=0u;i<32u;i++) {
        if(hasLocal && exterior && cam.mists!=0u && (depth==0u || (depth==1u && s.pdf==0.))) {
            let column=mist(s.r,s.h.t,time,n,i,fogDist+walked,fogOp);
            let add=s.weight*column.light;
            s.sum+=add;
            if(hasMedia && depth==0u && s.mask==1u) {s.vol+=add;}
            s.weight*=column.trans;
        }
        if(s.h.id==none) {break;}
        let m=objects[s.h.id];
        if(m.finish.w!=-4.) {break;}
        let k=512u+(depth*32u+i)*6u;
        let d=s.r.d;let p=s.r.o+s.h.t*d;
        let entry=dot(d,m.z.xyz)<0.;
        let norm=select(-m.z.xyz,m.z.xyz,entry);
        let ci=saturate(-dot(norm,d));let inv=1./m.medium.w;
        let eta=select(m.medium.w,inv,entry);
        let ct=sqrt(saturate(1.-eta*eta*(1.-ci*ci)));
        var rho=vec3f(dielectric(ci,eta,ct));
        if(m.film.x!=0. && ct>0.) {rho=reflectance(s.h.id,select(ct,ci,entry));}
        var mirror=reflect(d,norm);let through=eta*d+(eta*ci-ct)*norm;
        walked+=s.h.t*select(inv,1.,entry);
        if(entry && m.lamp.x>0.) {
            let clean=clearShare(m,p,ci,walked*pitch);
            if(depth==0u && clean<1.) {
                let v=dust(p,norm,m.cone.x,time,vec2f(draw(n,k+1u),draw(n,k+2u)));
                s.sum+=s.weight*(1.-clean)*saturate(m.base.xyz)*v;
            }
            s.weight*=clean;
        }
        if(!entry) {s.weight*=exp(-m.medium.xyz*s.h.t);}
        let choose=draw(n,k);let leg=m.cone.x/max(1.e-6,ct);
        let rear=p+leg*through;let back=rear+leg*reflect(through,norm);
        var outside=false;
        if(entry && m.cone.y>0. && onFace(m,rear) && onFace(m,back)) {
            if(m.cone.z>0.) {mirror=ripple(m,d,norm,draw(n,k+3u),draw(n,k+4u));}
            let beer=exp(-m.medium.xyz*leg);
            var front=rho;let transmit=(1.-rho)*(1.-rho)*beer;
            var ghost=transmit*rho*beer;let tail=(1.-rho)*rho*rho*beer*beer;
            if(depth==0u) {
                for(var j=0u;j<2u;j++) {
                    let light=paneLight(Ray(offset(select(p,back,j==1u),norm),mirror),
                                          time,pitch,walked+select(0.,2.*leg*inv,j==1u));
                    if(light.w!=0.) {
                        s.sum+=s.weight*select(front,ghost,j==1u)*light.xyz;
                        if(j==1u) {ghost=vec3f(0);} else {front=vec3f(0);}
                    }
                }
            }
            let a=peak(front);
            let b=peak(ghost);
            let c=peak(transmit);
            let t=peak(tail);
            let total=a+b+c+t;let pick=choose*total;
            if(pick<a+b) {
                let second=pick>=a;
                s.weight*=select(front,ghost,second)*(total/max(1.e-20,select(a,b,second)));
                s.r=Ray(offset(select(p,back,second),norm),mirror);
                if(second) {walked+=2.*leg*inv;}
                s.mask=4u;s.pdf=0.;
                outside=true;
            } else if(pick<a+b+c || t==0.) {
                s.weight*=transmit*(total/max(c,1.e-20));
                s.r.o=offset(rear,-norm);
                walked+=leg*inv;
                outside=true;
            } else {
                s.weight*=tail*(total/t);
                s.r=Ray(offset(back,-norm),through);
                walked+=2.*leg*inv;
            }
        } else {
            let chance=saturate(luma(rho));
            let turn=ct<=0. || choose<chance;
            s.weight*=select((1.-rho)/max(1.-chance,1.e-8),rho/max(chance,1.e-8),turn);
            s.r=Ray(offset(p,select(-norm,norm,turn)),unit(select(through,mirror,turn)));
            if(turn) {s.mask=4u;}
            s.pdf=0.;
            outside=turn==entry;
        }
        s.h=intersect(s.r,time,s.mask,far);
        if(hasFire) {
            let v=flame(s.r,s.h.t,time,draw(n,k+5u),select(vec3f(1),share,s.pdf>0.));
            let add=s.weight*v.xyz;
            s.sum+=add;
            if(hasMedia && depth==0u && s.mask==1u) {s.vol+=add;}
            s.weight*=v.w;
        }
        if(hasAir && exterior && outside) {
            s.weight*=attenuationWorld(s.r.o,s.r.d,s.h.t,hash32(n.seed+k+n.sample*53u));
        }
    }
    if(s.h.id!=none) {
        if(objects[s.h.id].finish.w==-4.) {
            s.weight=vec3f(0);
            s.h.id=none;
            return s;
        }
        s.r.o-=walked*s.r.d;s.h.t+=walked;
    }
    return s;
}

// As in pt_glint, use the next bounce's sample keys for a cover. If the
// continuation does not terminate on light, discard the probe entirely.
fn glint(r:Ray,time:f32,n:Net,depth:u32,mask:u32,width:f32,pitch:f32,scale:vec3f)->vec4f {
    if(hasFire || (hasLocal && cam.mists!=0u) || (hasVolume && cam.clusters!=0u)) {return vec4f(0);}
    let hit=intersect(r,time,mask,far);
    let sky=cam.shutter.z>0.;
    var s=Segment(r,hit,mask,vec3f(1),vec3f(0),0.,vec3f(0));
    if(hasPane && depth==0u && sky && cam.panes!=0u && hit.id!=none && objects[hit.id].finish.w==-4.) {
        s=panes(s,time,n,1u,pitch,vec3f(1),true,0.,0.);
    }
    if(hasLocal && s.h.id!=none && cam.fog0.x>0.) {return vec4f(0);}
    let trans=attenuationWorld(r.o,r.d,hit.t,hash32(n.seed+n.sample*53u+(depth+1u)*12u));
    let light=terminal(s.r,s.h,time,sky,width+pitch*s.h.t,scale*s.weight*trans);
    return vec4f(light.xyz*s.weight*trans,light.w);
}
