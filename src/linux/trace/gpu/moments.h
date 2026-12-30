// Shared shutter moments. Hardware ray queries hold parts that stand still, so a
// scene with much in motion gets one acceleration structure per moment, and all rays
// of one dispatch belong to the same moment. Every sample has its own. Where that would
// leave gaps in a long blur, neighbouring pixels take turns through a small tile.
#pragma once
#include "packet.h"
#include "../sampling.h"

enum {
  MomentTriangles=1<<15, // moving triangles that the shader's own traversal keeps up with
  MomentInstances=1<<19, // instances in all structures of a frame
  MomentLeast=32,        // samples that need a moment of their own
  MomentPixels=2,        // motion on screen between two moments of a tile
};
static_assert(MomentMost==256);
// Passes that look at one fixed moment, or draw it for themselves, need the scene
// as the shader's own traversal has it.
static inline bool pt_moments_fit(const Exposure *e) {
  const World *w=e->world;
  const float *c=w->c;
  if (w->orbit || w->stellar || c[BS_CAM_PROBE_ITERS] || c[BS_CAM_DI_CANDIDATES]) return false;
  if ((w->glass || w->panes) && c[BS_CAM_OPAQUE_SPP]>0 && c[BS_CAM_OPAQUE_SPP]<c[BS_CAM_SPP]) return false;
  uint64_t moving=0;
  for (unsigned j=0;j<w->count;j++)
    if (w->objects[j].moves) moving+=w->bank->meshes[w->objects[j].mesh].span.length/3;
  return moving>=MomentTriangles;
}
// The longest way in pixels that a part or the camera's view goes while the shutter is open.
static inline float pt_smear(const Exposure *e) {
  const World *w=e->world;
  Lens a=pt_lens(w->c,0),b=pt_lens(w->c,1);
  float most=0,scale=e->height/(2*lo(a.slope,b.slope));
  for (unsigned j=0;j<w->count;j++) {
    const Object *o=w->objects+j;
    if (!o->moves || !w->bank->meshes[o->mesh].tree.used) continue;
    Box box=node_box(w->bank->meshes[o->mesh].tree.nodes[0]);
    V mid=point(o->open,.5f*(box.min+box.max));
    float way=0,size=0,away=norm(mid-a.eye);
    for (unsigned k=0;k<8;k++) {
      V corner=v3(k&1 ? box.max.x : box.min.x,k&2 ? box.max.y : box.min.y,k&4 ? box.max.z : box.min.z);
      V p=point(o->open,corner);
      way=hi(way,norm(point(o->close,corner)-p));
      size=hi(size,norm(p-mid));
    }
    most=hi(most,way/hi(hi(away-size,.1f*away),1e-6f));
  }
  float view=norm(b.fwd-a.fwd)+norm(b.eye-a.eye)/hi(lo(a.focus,b.focus),1e-6f);
  return scale*(most+view)+.5f*e->height*(norm(b.right-a.right)+fabsf(b.slope/a.slope-1));
}
// The most samples that a pixel of this exposure takes.
static inline unsigned pt_most_samples(const World *w) {
  const float *c=w->c;
  unsigned count=(unsigned)c[BS_CAM_SPP];
  if (c[BS_CAM_HISTORY_COUNT] || w->stellar) count=hi(count,c[BS_CAM_EDGE_BUDGET]);
  return w->orbit ? hi(count,64) : count;
}
// Leaves `m` empty when each sample is to draw its own moment. This does not depend
// on the hardware: with and without ray queries a frame has the same samples.
static inline void pt_moments(const Exposure *e,Moments *m) {
  const float *c=e->world->c;
  unsigned count=pt_most_samples(e->world);
  *m=(Moments){0};
  if (!count || !pt_moments_fit(e)) return;
  float need=pt_smear(e)/MomentPixels;
  unsigned tile=1;
  while (tile<4 && count*tile*tile<need && 4*tile*tile*lo(count,MomentLeast)<=MomentMost) tile*=2;
  unsigned places=tile*tile;
  unsigned samples=lo(lo(count,MomentMost/places),MomentInstances/e->world->count/places);
  // Too many parts, or a blur too long: each sample keeps a time of its own.
  if (samples<lo(count,MomentLeast) || !(need<=2*samples*places)) return;
  m->tile=tile;
  m->samples=samples;
  // The dimension and the net that a pixel would use, with one seed per place in the tile.
  unsigned axis=c[BS_CAM_LENS_RADIUS] || c[BS_CAM_CLOSE_LENS_RADIUS] ? 4 : 2;
  for (unsigned k=0;k<places;k++)
    for (unsigned j=0;j<samples;j++)
      m->time[j*places+k]=draw((Net){hash32(k+1+(unsigned)c[BS_CAM_SAMPLE_TICK]*0x9e3779b9u),j,e->control&4},axis);
}
// Dispatches a batch and binds the structures of its moments.
static inline bool pt_send(Compute *g,WGPUCommandEncoder enc,WGPUComputePipeline pipe,TraceBuffers *b,Batch packet,
                           Binding *args,unsigned mask,const Extras *extra,const Moments *m,size_t stride) {
  unsigned tile=m->tile ? m->tile : 1,places=tile*tile,end=packet.end,slot=0;
  bool ok=true;
  for (unsigned j=packet.first;ok && j<end;j=m->tile ? j+1 : end)
    for (unsigned k=0;ok && k<places;k++,slot++) {
      if (m->tile) {
        unsigned at=j%m->samples*places+k;
        packet.first=j;
        packet.end=j+1;
        packet.tile=tile;
        packet.place=k;
        packet.moment=m->time[at];
        pt_query_at(b,at);
      }
      wgpuQueueWriteBuffer(g->queue,b->batch.handle,slot*stride,&packet,sizeof(Batch));
      args[0].offset=slot*stride;
      args[0].storage.size=args[0].offset+sizeof(Batch);
      ok=bs_dispatch_inputs(g,enc,pipe,args,mask,extra,(packet.width+8*tile-1)/(8*tile),(packet.rows+8*tile-1)/(8*tile),1);
    }
  return ok;
}
