// Acceleration structures for hardware ray queries: one BLAS per mesh, one
// TLAS per exposure, or one per moment of the shutter (moments.h).
// query.wgsl.inc traces them, and the rope hierarchy keeps what they cannot hold:
// other motion, bending meshes, oversized meshes and draws that coincide.
#include "packet.h"

#ifdef WGPU_NATIVE_ACCELERATION_STRUCTURES
// One submission builds this much at most and stays far below the watchdog.
enum { BuildMeshes=4096, BuildTriangles=1<<20 };
// wgpu's default maxBufferSize, which every device has. Larger meshes would also pass
// the size of one build, so they stay with the shader.
#define BufferLimit (256ull<<20)
typedef struct {
  WGPUBlasBuildEntry entry[BuildMeshes];
  uint32_t count,triangles;
} Builds;
struct Query {
  WGPUBlas *blas;
  size_t meshes;
  uint64_t version;
  WGPUTlas tlas[MomentMost];
  size_t capacity[MomentMost];
  WGPUBindGroupEntryTlas link;
};
static bool still(const World *w,const Object *o,bool moving) {
  Span s=w->bank->meshes[o->mesh].span;
  return (!o->moves || moving) && !o->canopy && !(s.count&MotionBit) &&
         32ull*(s.count&CountMask)<=BufferLimit && 4ull*s.length<=BufferLimit;
}
// Vulkan needs an invertible transform. The rope hierarchy divides by the same
// determinant, so a collapsed draw has no hits there either. A part in motion never
// collapses on its way: scene.c refuses it.
static bool visible(const World *w,const Object *o) {
  if (!o->mask || !w->bank->meshes[o->mesh].tree.used) return false;
  float det=dot(o->open.b.x,cross(o->open.b.y,o->open.b.z));
  return det!=0 && isfinite(det) && isfinite(o->open.o.x+o->open.o.y+o->open.o.z);
}
static uint64_t hash(uint64_t h,V v) {
  for (int j=0;j<3;j++) {
    float x=v[j]+0.f; // -0 becomes 0
    uint32_t bits;
    memcpy(&bits,&x,4);
    h=(h^bits)*0x9e3779b97f4a7c15u;
    h^=h>>32;
  }
  return h;
}
// For every key, the first position that holds the same one.
static uint32_t *firsts(const uint64_t *key,size_t n) {
  size_t size=4;
  while (size<2*n) size*=2;
  uint32_t *slot=calloc(size,4),*first=malloc(n*4);
  if (slot && first) for (size_t j=0;j<n;j++) {
    size_t at=key[j]&(size-1);
    while (slot[at] && key[slot[at]-1]!=key[j]) at=(at+1)&(size-1);
    if (!slot[at]) slot[at]=(uint32_t)j+1;
    first[j]=slot[at]-1;
  } else { free(first); first=NULL; }
  free(slot);
  return first;
}
// The driver returns any one of several hits at the same distance. The tracer
// wants the lowest draw, then the lowest triangle, so draws that share their
// place and shape stay in the rope hierarchy. Later copies of a triangle within
// a mesh are left out below.
bool pt_split(World *w,bool moving) {
  const Bank *bank=w->bank;
  uint64_t *key=malloc(w->count*sizeof *key);
  if (key) for (unsigned j=0;j<w->count;j++) {
    Object *o=w->objects+j;
    const Pose *p=&o->open;
    Span s=bank->meshes[o->mesh].span;
    o->rope=!still(w,o,moving);
    key[j]=j;
    if (o->rope || !visible(w,o)) continue;
    // Equal keys of different draws would only cost speed.
    const uint32_t *ix=bank->indices+s.index;
    uint64_t h=hash(hash(hash(hash(s.length,p->b.x),p->b.y),p->b.z),p->o);
    if (o->moves) h=hash(hash(hash(hash(h,o->close.b.x),o->close.b.y),o->close.b.z),o->close.o);
    for (unsigned k=0;k<3;k++)
      h=hash(hash(h,load3(bank->vertices+8ull*(s.start+ix[k]))),load3(bank->vertices+8ull*(s.start+ix[s.length-3+k])));
    key[j]=h;
  }
  uint32_t *first=key ? firsts(key,w->count) : NULL;
  free(key);
  bool any=false;
  for (unsigned j=0;j<w->count;j++) {
    Object *o=w->objects+j;
    if (!first) o->rope=true;
    else if (first[j]!=j) o->rope=w->objects[first[j]].rope=true;
  }
  for (unsigned j=0;j<w->count && !any;j++)
    any=!w->objects[j].rope && visible(w,w->objects+j);
  free(first);
  return any;
}
static bool same(const float *v,const uint32_t *a,const uint32_t *b) {
  unsigned met=0;
  for (int j=0;j<9;j++)
    if (peak(vabs(load3(v+8ull*a[j/3])-load3(v+8ull*b[j%3])))==0) met|=1u<<j/3|8u<<j%3;
  return met==63;
}
// The mesh's indices, with later copies of a triangle collapsed to a point.
// They keep their place, because the hit's triangle number is an index.
// An alpha_map without a cutoff then lets through a little more than on the CPU,
// which draws a number for each copy.
static uint32_t *unique(const Bank *bank,Span s) {
  size_t n=s.length/3;
  const float *v=bank->vertices+8ull*s.start;
  uint32_t *ix=malloc(12*n);
  uint64_t *key=malloc(n*sizeof *key);
  if (ix && key) {
    memcpy(ix,bank->indices+s.index,12*n);
    for (size_t j=0;j<n;j++) {
      key[j]=0;
      for (int k=0;k<3;k++) key[j]+=hash(1,load3(v+8ull*ix[3*j+k]));
    }
  }
  uint32_t *first=ix && key ? firsts(key,n) : NULL;
  if (first) {
    for (size_t j=0;j<n;j++)
      if (first[j]!=j && same(v,ix+3ull*first[j],ix+3*j)) ix[3*j+1]=ix[3*j+2]=ix[3*j];
  } else { free(ix); ix=NULL; }
  free(first);
  free(key);
  return ix;
}
static WGPUBuffer input(Compute *g,const void *data,size_t bytes) {
  WGPUBufferDescriptor desc=WGPU_BUFFER_DESCRIPTOR_INIT;
  desc.size=bytes;
  desc.usage=WGPUNativeBufferUsage_BlasInput|WGPUBufferUsage_CopyDst;
  WGPUBuffer b=wgpuDeviceCreateBuffer(g->device,&desc);
  if (b) wgpuQueueWriteBuffer(g->queue,b,0,data,bytes);
  return b;
}
static bool record(Compute *g,const Bank *bank,Span s,WGPUBlas *out,Builds *b) {
  uint32_t *ix=unique(bank,s);
  if (!ix) return false;
  WGPUBlasDescriptor desc={.vertexCount=s.count&CountMask,.indexCount=s.length};
  WGPUBlasBuildEntry *e=b->entry+b->count++;
  *e=(WGPUBlasBuildEntry){.vertexStride=32};
  e->vertexBuffer=input(g,bank->vertices+8ull*s.start,32ull*desc.vertexCount);
  e->indexBuffer=input(g,ix,4ull*s.length);
  free(ix);
  if (e->vertexBuffer && e->indexBuffer) *out=wgpuDeviceCreateBlas(g->device,&desc);
  e->blas=*out;
  b->triangles+=s.length/3;
  return *out!=NULL;
}
// One call lets the driver build side by side. It holds the inputs until then.
static bool submit(Compute *g,WGPUCommandEncoder *enc,Builds *b,bool ok) {
  if (ok) wgpuCommandEncoderBuildAccelerationStructures(*enc,b->count,b->entry,NULL,0,NULL);
  for (uint32_t j=0;j<b->count;j++) {
    if (b->entry[j].vertexBuffer) wgpuBufferRelease(b->entry[j].vertexBuffer);
    if (b->entry[j].indexBuffer) wgpuBufferRelease(b->entry[j].indexBuffer);
  }
  b->count=b->triangles=0;
  return ok && bs_flush(g,enc);
}
static void drop(Query *q,size_t first) {
  for (size_t j=first;j<q->meshes;j++) {
    if (q->blas[j]) wgpuBlasRelease(q->blas[j]);
    q->blas[j]=NULL;
  }
}
static WGPUTlasInstance place(const Object *o,Pose at,unsigned id,WGPUBlas blas) {
  V x=at.b.x,y=at.b.y,z=at.b.z,p=at.o;
  return (WGPUTlasInstance){.blas=blas,.customData=id,.mask=(uint8_t)o->mask,
    .transform={x.x,y.x,z.x,p.x, x.y,y.y,z.y,p.y, x.z,y.z,z.z,p.z}};
}
// Records one structure with every part where it is at time `t`.
static bool gather(Compute *g,Query *q,const World *w,WGPUTlasInstance *items,WGPUCommandEncoder enc,unsigned slot,float t) {
  size_t count=0;
  for (unsigned j=0;j<w->count;j++) {
    const Object *o=w->objects+j;
    if (!o->rope && visible(w,o)) items[count++]=place(o,at_time(o,t),j,q->blas[o->mesh]);
  }
  if (count>q->capacity[slot]) {
    if (q->tlas[slot]) wgpuTlasRelease(q->tlas[slot]);
    WGPUTlasDescriptor desc={.maxInstances=(uint32_t)count};
    q->tlas[slot]=wgpuDeviceCreateTlas(g->device,&desc);
    q->capacity[slot]=q->tlas[slot] ? count : 0;
  }
  if (!q->tlas[slot]) return false;
  wgpuCommandEncoderBuildAccelerationStructures(enc,0,NULL,q->tlas[slot],count,items);
  return true;
}
static bool update(Compute *g,Query *q,const World *w,const Moments *m,WGPUTlasInstance *items,Builds *b) {
  const Bank *bank=w->bank;
  WGPUCommandEncoder enc=wgpuDeviceCreateCommandEncoder(g->device,NULL);
  bool ok=enc!=NULL;
  for (unsigned j=0;ok && j<w->count;j++) {
    const Object *o=w->objects+j;
    if (o->rope || !visible(w,o)) continue;
    WGPUBlas *blas=q->blas+o->mesh;
    if (!*blas) {
      ok=record(g,bank,bank->meshes[o->mesh].span,blas,b);
      if (!ok || b->count==BuildMeshes || b->triangles>=BuildTriangles) ok=submit(g,&enc,b,ok);
    }
  }
  if (b->count) ok=submit(g,&enc,b,ok);
  unsigned n=m && m->tile ? m->samples*m->tile*m->tile : 1;
  for (unsigned k=0;ok && k<n;k++) ok=gather(g,q,w,items,enc,k,n>1 ? m->time[k] : 0);
  ok=ok && bs_flush(g,&enc);
  if (enc) wgpuCommandEncoderRelease(enc);
  return ok;
}
void pt_query_clear(TraceBuffers *b) {
  Query *q=b->query;
  if (!q) return;
  drop(q,0);
  for (unsigned k=0;k<MomentMost;k++)
    if (q->tlas[k]) wgpuTlasRelease(q->tlas[k]);
  free(q->blas);
  free(q);
  b->query=NULL;
}
void pt_query_at(TraceBuffers *b,unsigned moment) {
  Query *q=b->query;
  if (q) q->link.tlas=q->tlas[moment];
}
const char *pt_query(Compute *g,TraceBuffers *b,const World *w,const Moments *m,Extras *extra) {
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
  Builds *builds=calloc(1,sizeof *builds);
  bs_push(g);
  bool ok=items && builds && update(g,q,w,m,items,builds);
  free(items);
  free(builds);
  if (!bs_pop(g) || !ok) { pt_query_clear(b); return "cannot build acceleration structures"; }
  q->version=bank->version;
  q->link=(WGPUBindGroupEntryTlas){.chain={.sType=(WGPUSType)WGPUSType_BindGroupEntryTlas},.tlas=q->tlas[0]};
  WGPUBindGroupEntry entry=WGPU_BIND_GROUP_ENTRY_INIT;
  entry.binding=11;
  entry.nextInChain=&q->link.chain;
  extra->entries[extra->count++]=entry;
  return NULL;
}
#else
// Stock wgpu-native can name the feature but not build the structures.
bool pt_split(World *,bool) { return false; }
void pt_query_clear(TraceBuffers *) {}
void pt_query_at(TraceBuffers *,unsigned) {}
const char *pt_query(Compute *,TraceBuffers *,const World *,const Moments *,Extras *) { return "no ray queries in this wgpu-native"; }
#endif
