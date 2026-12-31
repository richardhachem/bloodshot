// Medium3D in open air behind a hull that rays really hit: any closed mesh, any
// number of boxes, among panes, mist and haze. Mirrors medium.c and
// medium_walk.h. A scene with a few plain boxes does without: nextStretch() in
// volume.wgsl.inc finds those by arithmetic.
const hasHulls=true;
const skipHulls=512u; // for the ray mask: see past every hull
// Mirrors MaskHull in packet.h.
fn isHull(id:u32)->bool {return (objects[id].mask&2048u)!=0u;}
struct HullFace { p:vec3f, n:vec3f, }
fn hullFace(h:Hit,time:f32)->HullFace {
    let f=face(h,time);
    let q=(1.-h.uv.x-h.uv.y)*f.p+h.uv.x*position(f.b,f.delta,time)+h.uv.y*position(f.c,f.delta,time);
    return HullFace(f.pose0.origin+f.pose0.axis*q,select(f.g,-f.g,dot(f.g,f.normal)<0.));
}
fn hullId(k:u32)->u32 {return u32(aux[cam.coal+2u*k].w);}
fn insideHull(k:u32,p:vec3f,time:f32)->bool {
    let q=pose(hullId(k),time);
    let o=(p-q.origin)*q.dual;
    return all(o>aux[cam.coal+2u*k].xyz) && all(o<aux[cam.coal+2u*k+1u].xyz);
}
fn hullHidden(id:u32,mask:u32)->bool {return mask==1u && (u32(objects[id].offset.w)&1u)==0u;}
// The volumes that `p` lies in, the largest first.
fn hullsAround(p:vec3f,mask:u32,time:f32)->MediumStack {
    var media=MediumStack();
    for(var k=0u;k<cam.clusters;k++) {
        if(!hullHidden(hullId(k),mask) && insideHull(k,p,time)) {mediumPush(&media,hullId(k));}
    }
    return media;
}
// Where a hull touches a solid, the solid counts.
fn solidAtHull(r:Ray,mask:u32,time:f32,h:Hit)->Hit {
    if(h.id==none || !isHull(h.id)) {return h;}
    let f=hullFace(h,time);
    let n=select(f.n,-f.n,dot(f.n,r.d)>0.);
    let shift=length(offset(f.p,-n)-f.p);
    let back=max(1./65536.,h.t/131072.);
    let ahead=max(back,2.*shift/max(abs(dot(r.d,n)),.02)+1./65536.);
    let solid=traverse(r,time,mask|skipHulls,max(0.,h.t-back),h.t+ahead);
    if(solid.id!=none) {return solid;}
    return h;
}
// Through the hull at `h`, and through every other one that shares the place.
fn crossHull(h:Hit,r:Ray,mask:u32,time:f32,media:ptr<function,MediumStack>)->Ray {
    let f=hullFace(h,time);
    let enter=dot(f.n,r.d)<=0.;
    let n=select(-f.n,f.n,enter);
    let next=offset(f.p,-n);
    if(enter) {mediumPush(media,h.id);} else {mediumRemove(media,h.id);}
    if(cam.clusters>1u) {
        let before=offset(f.p,n);
        for(var k=0u;k<cam.clusters;k++) {
            let id=hullId(k);
            if(id==h.id || hullHidden(id,mask)) {continue;}
            let now=insideHull(k,next,time);
            if(now==insideHull(k,before,time)) {continue;}
            if(now) {mediumPush(media,id);} else {mediumRemove(media,id);}
        }
    }
    return Ray(next,r.d);
}
// The same for a shadow ray, which keeps its origin. First every exit, then
// the entries from the largest volume on, whatever the order of the draws.
fn crossHullShadow(hit:u32,enter:bool,r:Ray,span:vec2f,time:f32,casing:u32,media:ptr<function,MediumStack>) {
    for(var pass0=0u;pass0<2u;pass0++) {
        for(var k=0u;k<cam.clusters;k++) {
            let id=hullId(k);
            var now=enter;
            if(id!=hit) {
                let m=objects[id];
                if((m.mask&2u)==0u || (casing!=0u && ((u32(m.offset.w)>>1u)&255u)==casing)) {continue;}
                let q=pose(id,time);
                let o=(r.o-q.origin)*q.dual;let d=r.d*q.dual;
                let low=aux[cam.coal+2u*k].xyz;let high=aux[cam.coal+2u*k+1u].xyz;
                let flat0=abs(d)<vec3f(1.e-12);
                if(any(flat0 & ((o<=low) | (o>=high)))) {continue;}
                let inv=1./select(d,vec3f(1),flat0);
                let a=(low-o)*inv;let b=(high-o)*inv;
                let t0=peak(select(min(a,b),vec3f(-far),flat0));
                let t1=-peak(-select(max(a,b),vec3f(far),flat0));
                if(!(t1>t0)) {continue;}
                now=t0<=span.y && span.y<t1;
                if(now==(t0<=span.x && span.x<t1)) {continue;}
            }
            if(pass0==0u && !now) {mediumRemove(media,id);}
            if(pass0==1u && now) {mediumPush(media,id);}
        }
    }
}
