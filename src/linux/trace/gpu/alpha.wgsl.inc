// Cutouts: alpha_map decides whether a ray meets a triangle, as in bvh.c.
// covKey names the path, so a ray that steps past a hit repeats its answers.
// The traversal and the path's keys follow the scheme in xjdr-alt's 6970aa8.
var<private> covKey:u32=0u;
fn alphaBinding(id:u32)->u32 {
    let v=u32(abs(objects[id].pbr.w));
    return select(v,v-1u,v>0u)&65535u;
}
// With a cutout, optic.w is its cutoff and no longer the medium's peak.
fn scatterRate(id:u32)->f32 {
    if(hasAlpha && alphaBinding(id)!=0u) {return peak(objects[id].scatter.xyz);}
    return objects[id].optic.w;
}
fn coverageKey(r:Ray)->u32 {
    let v=(bitcast<vec3u>(r.o)*vec3u(0x9e3779b9u,0x85ebca6bu,0xc2b2ae35u))^
          (bitcast<vec3u>(r.d)*vec3u(0x27d4eb2du,0x94d049bbu,0x369dea0fu));
    return covKey^hash32(v.x^v.y^v.z);
}
// Paint word 7 from 2 to 3 is the vertex's own coverage (bs_paint_vertex_alpha).
fn paintAlpha(vertex:u32)->f32 {
    let w=vertexAt(vertex).b.w;
    return select(1.,w-2.,w>=2.);
}
// `ix` addresses the triangle's three vertices, `tri` is its number in the mesh.
fn alphaCovered(id:u32,ix:u32,tri:u32,bc:vec2f,key:u32)->bool {
    let binding=alphaBinding(id);
    if(binding==0u) {return true;}
    let i=vec3u(indexAt(ix),indexAt(ix+1u),indexAt(ix+2u));
    let a=vertexAt(i.x).b.zw;
    let uv=a+(vertexAt(i.y).b.zw-a)*bc.x+(vertexAt(i.z).b.zw-a)*bc.y;
    let scale=objects[id].maps.w;
    let st=clamp(uv*vec2f(scale,-scale)+vec2f(0,1),vec2f(-1.e30),vec2f(1.e30));
    var alpha=saturate(textureLevel(f32(binding),false,st,0.).x);
    let span=objects[id].span;
    if(hasPaint && (span&BS_SPAN_PAINT)!=0u) {
        let v=i+(span&BS_SPAN_COUNT_MASK)+closeOffset(span);
        let first=paintAlpha(v.x);
        alpha*=saturate(first+bc.x*(paintAlpha(v.y)-first)+bc.y*(paintAlpha(v.z)-first));
    }
    let cutoff=objects[id].optic.w;
    if(cutoff>0.) {return alpha>=cutoff;}
    return alpha>random01(key^hash32(id+0x1cc3u)^hash32(tri+0x2351u));
}
