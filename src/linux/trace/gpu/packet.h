#pragma once
#include "../../compute.h"
#include "../transport.h"
#include "../maps.h"

enum { PageWidth=8192, MaxPages=8192 };
typedef struct {
  Storage buffer;
  WGPUTexture texture;
  WGPUTextureView view;
  size_t capacity,written;
} Table;
typedef struct {
  WGPUTexture texture;
  WGPUTextureView view;
  WGPUSampler sampler;
  unsigned width,height,depth;
  WGPUTextureFormat format;
  uint64_t tag; // what volume.c last uploaded
} Volume;
typedef struct Query Query;
typedef struct TraceBuffers {
  Volume volume;
  Query *query;
  Storage batch,objects,result,read,aux;
  Table nodes,indices,vertices,atlas;
  uint64_t bank_version,maps_version;
  int sky;
  // Two words per mesh: its root node, then its first entry from triples().
  uint32_t *roots;
  size_t node_count,index_count,pose_word;
  bool triangles;
} TraceBuffers;

// Exact counts include the cached prefix and each posed mesh instance.
// Keep the sizes on the host; no bounds decision depends on the driver.
typedef struct {
  size_t nodes,words,vertices,sky,texels;
  unsigned rows;
  // `triangles` adds the vertex triples that hardware ray queries look up.
  bool paged,triangles;
} Layout;

// film.wgsl.inc. Chunks use aligned uniform offsets, not queue writes to
// one address between commands in a single submission.
typedef struct {
  float camera[CameraWords];
  uint32_t width,height,top,lights,origin,rows,first,end,sky,align,sw,sh,mode;
  float env_p;
  uint32_t backdrop,di_base,di_origin,di_rows,di_fields,cells,iteration,panes;
  uint32_t stellar,draws,orbit,count,coal,clusters;
  V4 domain;
  float map_pitch;
  uint32_t pilots,mists;
  float contact_range,contact_loss;
  float fog_sun_inscatter,fog_anisotropy;
  uint32_t cloth; // where pt_cloth's rows start in aux
  V4 fog0,fog1,glass;
} Batch;
// Above the ray mask in DrawPacket.mask: the 1-based Medium3D, a tagged solid of
// index 1, and the dielectric_priority in the top byte.
enum { MaskMedium=12, MaskAir=1<<23, MaskPriority=24 };
typedef struct {
  Material m;
  V4 nx,ny,nz;
  uint32_t mesh,mask,span,light;
} DrawPacket;
typedef struct {
  V4 total,normal_z,tint_rough;
  uint32_t id,samples;
  float second,third;
  V4 worst,next;
} Pixel;
static_assert(sizeof(Batch)==528 && offsetof(Batch,sw)==360 && offsetof(Batch,backdrop)==376 && offsetof(Batch,domain)==432 && offsetof(Batch,fog0)==480);
static_assert(sizeof(DrawPacket)==4*DrawWords+64 && sizeof(DrawPacket)==480 && sizeof(Pixel)==96);
// A scene as its shader binds it, for a pass that follows the tracer.
typedef struct {
  Batch packet;
  Binding args[9];
  Extras extra;
  unsigned mask;
  WGPUComputePipeline pipe;
} Bound;
#pragma GCC visibility push(hidden)
// Leaves args[7], the output, to the caller.
const char *pt_bind_shafts(Compute *g,Scene *s,const Exposure *e,Bound *out);
bool pt_reserve(Compute *g,Table *table,bool paged,size_t bytes);
void pt_write(Compute *g,Table *table,size_t offset,const void *data,size_t bytes);
size_t pt_clusters(const World *w,Batch *batch);
const char *pt_volume(Compute *g,TraceBuffers *b,const World *w,Batch *packet,Extras *extra);
bool pt_open_volume(Compute *g,Volume *v,unsigned width,unsigned height,unsigned depth,WGPUTextureFormat format);
void pt_bind_volume(const Volume *v,Extras *extra);
const char *pt_media_refusal(const World *w);
size_t pt_media_words(const World *w,Batch *batch);
const char *pt_media(Compute *g,TraceBuffers *b,const World *w,Batch *packet,Extras *extra);
size_t pt_tile(const Exposure *e,Batch *batch);
const char *pt_cloth(Compute *g,TraceBuffers *b,const World *w,const Batch *batch);
bool pt_cloth_on(const BsMatExt *ext);
bool pt_cloth_planes(const BsMatExt *ext);
// Without a plan, checks only what the scene uses: that needs no device.
const char *pt_layout(const Exposure *e,size_t storage,bool triangles,Layout *plan);
bool pt_split(World *w);
void pt_query_clear(TraceBuffers *b);
const char *pt_query(Compute *g,TraceBuffers *b,const World *w,Extras *extra);
const char *pt_pack(Compute *gpu,TraceBuffers *b,const World *w,const Layout *plan,Batch *batch);
#pragma GCC visibility pop
