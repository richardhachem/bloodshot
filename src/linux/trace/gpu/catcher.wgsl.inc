// pt_catch in catcher.c: (share, open, lost, power) of one camera sample on a shadow catcher.
fn isCatcher(id:u32)->bool {return objects[id].finish.w==0. && (u32(objects[id].offset.w)&262144u)!=0u;}
fn caught(h:Hit,r:Ray,time:f32,through:f32,n:Net,key:u32)->vec4f {
    var g=face(h,time).g;
    if(dot(g,r.d)>0.) {g=-g;}
    let p=offset(r.o+h.t*r.d,g);
    var open=0.;var lost=0.;
    for(var k=0u;k<2u;k++) {
        var s:Light;
        if(k==0u) {
            if(cam.lights==0u && cam.envP<=0.) {continue;}
            s=propose(p,p,vec3f(0),draw(n,key+5u),draw(n,key+6u),draw(n,key+7u),false,false);
            if(!(s.pdf>0.)) {continue;}
            s.power*=max(0.,dot(g,s.d))/(pi*s.pdf);
        } else {
            let radius=draw(n,key+9u);
            s.d=basis(g)*vec3f(disk(draw(n,key+8u),radius),sqrt(1.-radius));
            s.length=far;
            s.power=cam.sky.xyz+cam.dome.xyz*pow(saturate(s.d.y),cam.dome.w);
        }
        let light=luma(s.power)*through;
        if(!(light>0. && light<1.e30)) {continue;}
        let murk=Murk(none,1.,8.,hash32(n.seed+n.sample*53u+key+k));
        let seen=visibilitySkipped(Ray(p,s.d),s.length,time,0.,s.skip|256u,none,murk).tau;
        open+=light;
        lost+=max(0.,light-luma(s.power*seen)*through);
    }
    return vec4f(through,open,lost,open*open);
}
