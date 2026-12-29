// Maps projected along the three axes instead of a mesh's own UVs, as in mat_ext.h:
// world space for Material3D.triplanar_scale, object space for a triplanar mask.
// dispatch.c leaves this file out of every scene without them.
const hasTri=true;
struct Planes {
    on:bool, p:vec3f, w:vec3f, sign:vec3f, scale:f32, pitch:f32,
}
fn planes(p:vec3f,n:vec3f,scale:f32,pitch:f32,mirrored:bool)->Planes {
    var w=n*n;
    w*=w;
    let sum=w.x+w.y+w.z;
    w=select(vec3f(0,0,1),w/sum,sum>1.e-12);
    return Planes(true,p,select(w,vec3f(0),w<=vec3f(1.e-4)),
                  select(vec3f(1),select(vec3f(1),vec3f(-1),n<vec3f(0)),mirrored),scale,pitch*abs(scale));
}
// A square footprint gives textureMap the one mip level of pt_tri_map.
fn planeUv(t:Planes,k:u32,index:f32,color:bool,mirrored:bool)->UV {
    var q=t.p.xy*vec2f(t.sign.z,1);
    if(k==0u) {q=vec2f(select(1.,-t.sign.x,mirrored)*t.p.z,t.p.y);}
    if(k==1u) {q=vec2f(t.p.x,select(1.,-t.sign.y,mirrored)*t.p.z);}
    let size=vec2f(texelAt(2u*((u32(index)&4095u)-1u)+u32(color)).xy);
    let d=t.pitch*max(size.x,size.y)/size;
    return UV(vec2f(q.x*t.scale,1.-q.y*t.scale),vec2f(d.x,0),vec2f(0,d.y));
}
// The bend of a normal seen on plane k, before its part along n is removed.
fn planeBend(t:Planes,k:u32,slope:vec2f)->vec3f {
    if(k==0u) {return vec3f(0,slope.y,-t.sign.x*slope.x);}
    if(k==1u) {return vec3f(slope.x,0,-t.sign.y*slope.y);}
    return vec3f(t.sign.z*slope.x,slope.y,0);
}
