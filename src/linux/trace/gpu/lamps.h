// One picture per light group (BLOODSHOT_AOV=light_groups) from the wgpu tracer.
#pragma once
#include "packet.h"

enum { LampPlanes=2 }; // Pixel records that hold a pixel's eight sums
static const uint64_t LampsOn=1ull<<32;
static const char lamps[]={
#embed "lamps.wgsl.inc"
,0};
// The same names for a frame that keeps no light apart.
static const char together[]=
  "fn tally(group:u32,power:vec3f) {}\n"
  "fn lampGroup(m:Object)->u32 {return 0u;}\n"
  "fn lampsLoad(at:u32,strip:u32) {}\n"
  "fn lampsStart() {}\n"
  "fn lampsEnd() {}\n"
  "fn lampsStore(at:u32,strip:u32,scale:vec3f) {}\n";
// `a` and `b` are the pixel's two records, in the order of lampsStore.
static inline PtLightGroups pt_lamps(const Pixel *a,const Pixel *b) {
  return (PtLightGroups){{a->total.xyz,a->normal_z.xyz,a->tint_rough.xyz,a->worst.xyz,a->next.xyz,
                          b->total.xyz,b->normal_z.xyz,b->tint_rough.xyz}};
}
