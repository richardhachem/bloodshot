// The light of one pixel, kept apart by Material3D and lamp `light_group`, for
// BLOODSHOT_AOV=light_groups. Two more records a pixel hold the eight sums.
var<private> lamps:array<vec3f,8>; // this camera path
var<private> lampSums:array<vec3f,8>;
fn tally(group:u32,power:vec3f) {lamps[group&7u]+=power;}
// pt_light_group: bits 10 to 12 of an instance, a lamp or a bounce card.
fn lampGroup(m:Object)->u32 {
    return select(0u,(u32(m.offset.w)>>10u)&7u,m.finish.w>=0. || m.finish.w==-3.);
}
fn lampsLoad(at:u32,strip:u32) {
    if(cam.first==0u) {return;}
    let a=pixels[at];let b=pixels[at+strip];
    lampSums=array<vec3f,8>(a.total.xyz,a.normalZ.xyz,a.tintRough.xyz,a.worst.xyz,a.next.xyz,
                            b.total.xyz,b.normalZ.xyz,b.tintRough.xyz);
}
fn lampsStart() {lamps=array<vec3f,8>();}
fn lampsEnd() {
    for(var k=0u;k<8u;k++) {lampSums[k]+=finiteVec(lamps[k]);}
}
fn lampsStore(at:u32,strip:u32,scale:vec3f) {
    for(var k=0u;k<8u;k++) {lampSums[k]*=scale;}
    var a:Pixel;var b:Pixel;
    a.total=vec4f(lampSums[0],0.);a.normalZ=vec4f(lampSums[1],0.);a.tintRough=vec4f(lampSums[2],0.);
    a.worst=vec4f(lampSums[3],0.);a.next=vec4f(lampSums[4],0.);
    b.total=vec4f(lampSums[5],0.);b.normalZ=vec4f(lampSums[6],0.);b.tintRough=vec4f(lampSums[7],0.);
    pixels[at]=a;pixels[at+strip]=b;
}
