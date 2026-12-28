// Acceleration structures for hardware ray queries: one BLAS per mesh, one
// TLAS per exposure. wgpu has no motion blur, so moving and deforming draws
// stay in the rope hierarchy and query.wgsl.inc covers only the rest.
#include "packet.h"

bool pt_still(const World *w,const Object *o) {
  return !o->moves && !o->canopy && !(w->bank->meshes[o->mesh].span.count&MotionBit);
}
#ifdef WGPU_NATIVE_ACCELERATION_STRUCTURES
struct Query {
  WGPUBlas *blas;
  size_t meshes,capacity;
  uint64_t version;
  WGPUTlas tlas;
  WGPUBindGroupEntryTlas link;
};
// Vulkan needs an invertible transform. The rope hierarchy divides by the same
// determinant, so a collapsed draw has no hits there either.
static bool visible(const World *w,const Object *o) {
  if (!o->mask || !w->bank->meshes[o->mesh].tree.used || !pt_still(w,o)) return false;
  float det=dot(o->open.b.x,cross(o->open.b.y,o->open.b.z));
  return det!=0 && isfinite(det) && isfinite(o->open.o.x+o->open.o.y+o->open.o.z);
}
bool pt_queryable(const World *w) {
  // Draw ids travel in the 24-bit custom index.
  if (w->count>1u<<24) return false;
  for (unsigned j=0;j<w->count;j++)
    if (visible(w,w->objects+j)) return true;
  return false;
}
static WGPUBuffer input(Compute *g,const void *data,size_t bytes) {
  WGPUBufferDescriptor desc=WGPU_BUFFER_DESCRIPTOR_INIT;
  desc.size=bytes;
  desc.usage=WGPUNativeBufferUsage_BlasInput|WGPUBufferUsage_CopyDst;
  WGPUBuffer b=wgpuDeviceCreateBuffer(g->device,&desc);
  if (b) wgpuQueueWriteBuffer(g->queue,b,0,data,bytes);
  return b;
}
// The driver keeps the inputs alive until the build has run.
static bool build(Compute *g,WGPUCommandEncoder enc,const Bank *bank,const Mesh *m,WGPUBlas *out) {
  uint32_t nv=m->span.count&CountMask,ni=m->span.length;
  WGPUBuffer v=input(g,bank->vertices+8ull*m->span.start,32ull*nv);
  WGPUBuffer i=input(g,bank->indices+m->span.index,4ull*ni);
  WGPUBlasDescriptor desc={.vertexCount=nv,.indexCount=ni};
  *out=v && i ? wgpuDeviceCreateBlas(g->device,&desc) : NULL;
  if (*out) {
    WGPUBlasBuildEntry entry={.blas=*out,.vertexBuffer=v,.vertexStride=32,.indexBuffer=i};
    wgpuCommandEncoderBuildAccelerationStructures(enc,1,&entry,NULL,0,NULL);
  }
  if (v) wgpuBufferRelease(v);
  if (i) wgpuBufferRelease(i);
  return *out!=NULL;
}
static void drop(Query *q,size_t first) {
  for (size_t j=first;j<q->meshes;j++) {
    if (q->blas[j]) wgpuBlasRelease(q->blas[j]);
    q->blas[j]=NULL;
  }
}
static WGPUTlasInstance place(const Object *o,unsigned id,WGPUBlas blas) {
  V x=o->open.b.x,y=o->open.b.y,z=o->open.b.z,p=o->open.o;
  return (WGPUTlasInstance){.blas=blas,.customData=id,.mask=(uint8_t)o->mask,
    .transform={x.x,y.x,z.x,p.x, x.y,y.y,z.y,p.y, x.z,y.z,z.z,p.z}};
}
static bool update(Compute *g,Query *q,const World *w,WGPUTlasInstance *items) {
  const Bank *bank=w->bank;
  WGPUCommandEncoder enc=wgpuDeviceCreateCommandEncoder(g->device,NULL);
  if (!enc) return false;
  bool ok=true;
  size_t count=0;
  for (unsigned j=0;ok && j<w->count;j++) {
    const Object *o=w->objects+j;
    if (!visible(w,o)) continue;
    WGPUBlas *blas=q->blas+o->mesh;
    if (!*blas) ok=build(g,enc,bank,bank->meshes+o->mesh,blas);
    if (ok) items[count++]=place(o,j,*blas);
  }
  if (ok && count>q->capacity) {
    if (q->tlas) wgpuTlasRelease(q->tlas);
    WGPUTlasDescriptor desc={.maxInstances=(uint32_t)count};
    q->tlas=wgpuDeviceCreateTlas(g->device,&desc);
    q->capacity=q->tlas ? count : 0;
    ok=q->tlas!=NULL;
  }
  if (ok) wgpuCommandEncoderBuildAccelerationStructures(enc,0,NULL,q->tlas,count,items);
  WGPUCommandBuffer cb=wgpuCommandEncoderFinish(enc,NULL);
  wgpuCommandEncoderRelease(enc);
  if (!cb) return false;
  if (ok) wgpuQueueSubmit(g->queue,1,&cb);
  wgpuCommandBufferRelease(cb);
  return ok;
}
void pt_query_clear(TraceBuffers *b) {
  Query *q=b->query;
  if (!q) return;
  drop(q,0);
  if (q->tlas) wgpuTlasRelease(q->tlas);
  free(q->blas);
  free(q);
  b->query=NULL;
}
const char *pt_query(Compute *g,TraceBuffers *b,const World *w,Extras *extra) {
  const Bank *bank=w->bank;
  size_t meshes=bank->ns/4;
  if (!b->query && !(b->query=calloc(1,sizeof *b->query))) return "cannot allocate ray queries";
  Query *q=b->query;
  // The same three residency states as the rope hierarchy in packet.c.
  if (q->meshes!=meshes || q->version<bank->prefix) {
    drop(q,0);
    q->meshes=0;
    WGPUBlas *blas=realloc(q->blas,meshes*sizeof *blas);
    if (!blas) return "cannot allocate ray queries";
    memset(blas,0,meshes*sizeof *blas);
    q->blas=blas;
    q->meshes=meshes;
  } else if (q->version!=bank->version) drop(q,meshes-1);
  WGPUTlasInstance *items=malloc(w->count*sizeof *items);
  if (!items) return "cannot allocate ray queries";
  bs_push(g);
  bool ok=update(g,q,w,items);
  free(items);
  if (!bs_pop(g) || !ok) { pt_query_clear(b); return "cannot build acceleration structures"; }
  q->version=bank->version;
  q->link=(WGPUBindGroupEntryTlas){.chain={.sType=(WGPUSType)WGPUSType_BindGroupEntryTlas},.tlas=q->tlas};
  WGPUBindGroupEntry entry=WGPU_BIND_GROUP_ENTRY_INIT;
  entry.binding=11;
  entry.nextInChain=&q->link.chain;
  extra->entries[extra->count++]=entry;
  return NULL;
}
#else
// Stock wgpu-native can name the feature but not build the structures.
bool pt_queryable(const World *) { return false; }
void pt_query_clear(TraceBuffers *) {}
const char *pt_query(Compute *,TraceBuffers *,const World *,Extras *) { return "no ray queries in this wgpu-native"; }
#endif
