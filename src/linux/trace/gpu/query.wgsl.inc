// Hardware traversal of the draws that hold still during the shutter. The
// committed distance is reported as it stands: visibility steps past a hit
// by feeding it back as `start`, so a recomputed one could hit twice.
@group(0) @binding(11) var still:acceleration_structure;
fn infinite(v:vec3f)->bool {return any((bitcast<vec3u>(v)&vec3u(0x7f800000u))==vec3u(0x7f800000u));}
fn hardware(r:Ray,mask:u32,start:f32,end:f32,cover:u32)->Hit {
    // Vulkan leaves such rays undefined, and bs_kernels drops wgpu's check.
    if(infinite(r.o) || infinite(r.d) || !(start>=0. && start<=end)) {return Hit(end,vec2f(0),none,none);}
    var q:ray_query;
    // Opaque (1), plus any hit (4) for a plain shadow ray. The hardware mask is
    // one byte, which leaves out the nearestShadow flag. The structures are built
    // opaque; with a cutout in the scene, or hulls to see past, no opaque (2) makes
    // every triangle ask.
    let past=hasHulls && (mask&skipHulls)!=0u;
    let opaque=select(1u,2u,hasAlpha || past);
    rayQueryInitialize(&q,still,RayDesc(select(opaque,opaque|4u,mask==2u),mask&255u,start,end,r.o,r.d));
    if(hasAlpha || hasHulls) {
        while(rayQueryProceed(&q)) {
            let c=rayQueryGetCandidateIntersection(&q);
            let id=c.instance_custom_data;
            if(past && isHull(id)) {continue;}
            if(!hasAlpha || alphaCovered(id,objects[id].mesh+3u*c.primitive_index,c.primitive_index,c.barycentrics,cover)) {
                rayQueryConfirmIntersection(&q);
            }
        }
    } else {
        // Every triangle is opaque, so one call finishes the traversal.
        let more=rayQueryProceed(&q);
    }
    let h=rayQueryGetCommittedIntersection(&q);
    if(h.kind==RAY_QUERY_INTERSECTION_NONE) {return Hit(end,vec2f(0),none,none);}
    let id=h.instance_custom_data;
    return Hit(h.t,h.barycentrics,id,objects[id].mesh+3u*h.primitive_index);
}
