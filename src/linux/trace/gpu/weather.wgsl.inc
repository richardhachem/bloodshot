// Material3D.weather, as in pt_apply_weather and pt_weather_ao: a mottle of pigment, grime
// that climbs from the ground and runs down walls, dust on top, and dirt in the corners.
// dispatch.c leaves this file out of every scene without it.
const hasWeather=true;
// Rows 6 to 11 of clothRow: ao, mottle, top, grime, weather_params, then grime_base_y,
// top_threshold, streak_scale and weather_flags.
fn weathered(id:u32)->bool {return (u32(clothRow(id,11u).w)&14u)!=0u;}
fn weather(s:ptr<function,Surface>,bump:ptr<function,vec3f>,id:u32,p:vec3f,n:vec3f,pitch:f32) {
    let more=clothRow(id,11u);
    let flags=u32(more.w);
    let mottle=clothRow(id,7u);
    let knobs=clothRow(id,10u);
    let sc=max(mottle.w,1.e-4);
    if((flags&2u)!=0u) {
        let q=p*sc;
        let fp=pitch*sc;
        let f=1.-smoothstep(vec3f(.25),vec3f(.9),fp*vec3f(1,3.17,11.3));
        let n0=select(vec4f(0),relief(q),f.x>0.);
        let n1=select(vec4f(0),relief(q.yzx*3.17+.65*n0.w).zxyw,f.y>0.);
        let n2=select(vec4f(0),relief(q.zxy*11.3+.45*n1.w).yzxw,f.z>0.);
        let val=f.x*.55*n0.w+f.y*.30*n1.w+f.z*.15*n2.w;
        if(mottle.x>0.) {
            let shift=1.+mottle.x*(1.15*val+vec3f(.08,.01,-.09)*(f.x*n0.w));
            (*s).base=saturate((*s).base*max(vec3f(.12),shift));
        }
        if(mottle.y>0.) {(*s).rough=saturate((*s).rough+mottle.y*(.65*val+.25*f.y*n1.w));}
        if(mottle.z>0.) {
            let grad=f.x*.35*n0.xyz+f.y*.45*n1.xyz+f.z*.55*n2.xyz;
            *bump-=mottle.z*(grad-n*dot(n,grad));
            (*s).rough=sqrt(saturate(sq((*s).rough)+(1.-f.z*f.z)*.04*sq(min(mottle.z,1.5))));
        }
    }
    if((flags&8u)!=0u) {
        let grime=clothRow(id,9u);
        var ground=0.;
        if(grime.w>0. && knobs.z>0.) {
            let h=(p.y-more.x)/max(knobs.z,1.e-4);
            let gn=.65*relief(p*vec3f(1.8,.9,1.8)*sc).w+.35*relief(p*vec3f(6.1,2.7,6.1)*sc).w;
            ground=grime.w*(1.-smoothstep(0.,1.,h+.55*gn));
        }
        var streak=0.;
        let wall=smoothstep(.15,.65,1.-abs(n.y));
        if(knobs.w>0. && wall>0.) {
            let at=p*vec3f(6.5,.38,6.5)*max(more.z,1.e-4);
            let s0=relief(at).w+.5;
            let s1=relief(at*vec3f(2.7,1.6,2.7)+vec3f(0,1.3*s0,0)).w+.5;
            streak=knobs.w*wall*smoothstep(.46,.78,.62*s0+.38*s1);
        }
        let g=saturate(ground+streak*(1.-ground));
        (*s).base=mix((*s).base,grime.xyz,g);
        (*s).rough=mix((*s).rough,max((*s).rough,.86),g*.75);
        (*s).metal*=1.-.85*g;
    }
    if((flags&4u)!=0u) {
        let top=clothRow(id,8u);
        let raw=n+*bump;
        let up=select(n,unit(raw),dot(raw,raw)>1.e-12);
        let tn=.6*relief(p*(2.3*sc)+vec3f(13.7,0,7.1)).w+.4*relief(p*(8.9*sc)).w;
        let t=top.w*smoothstep(more.y-.18,more.y+.18,up.y+.42*tn);
        (*s).base=mix((*s).base,top.xyz,t);
        (*s).rough=mix((*s).rough,knobs.y,t);
        (*s).metal*=1.-t;
        *bump*=1.-.35*t;
    }
}
fn corners(s:ptr<function,Surface>,id:u32,time:f32,seed:u32,depth:u32) {
    if((u32(clothRow(id,11u).w)&1u)==0u) {return;}
    let ao=clothRow(id,6u);
    let rays=select(1u,2u,depth==0u);
    let b=basis((*s).geometric);
    var hits=0.;
    for(var k=0u;k<rays;k++) {
        let rk=hash32(seed^(0x3c6ef372u+k*0x9e3779b9u));
        let u=random01(rk);
        let d=disk(random01(rk+0x85ebca6bu),u);
        let v=visibility(Ray(offsetErr((*s).point,(*s).geometric,(*s).err),b*vec3f(d,sqrt(max(0.,1.-u)))),clothRow(id,10u).x,time);
        if(any(v<vec3f(1))) {hits+=1.-saturate(luma(v));}
    }
    let occ=hits/f32(rays)*ao.w;
    (*s).base=mix((*s).base,(*s).base*ao.xyz,occ);
    (*s).rough=mix((*s).rough,max((*s).rough,.92),occ*.75);
    (*s).metal*=1.-.65*occ;
}
