#pragma once
#include "../../compute.h"
#include "../transport.h"
#include "../maps.h"

enum { PageWidth=8192, MaxPages=8192, FogAirExtWords=16 };
static inline bool pt_has_fog_air_ext(const World *w) {
  return w->fog3.x>0.f || w->fog3.y>0.f || w->fog3.z>0.f || w->fog4.z>0.f ||
         w->air0.y>0.f || w->air0.z>0.f || w->air1.x>0.f || w->air1.y>0.f ||
         w->env_cam.w>0.f;
}
static inline bool pt_mat_ext_full(const BsMatExt *ext) {
  return ext && (ext->present_bits ||
                 (ext->weather_flags&~(uint32_t)BS_WEATHER_TRIPLANAR) ||
                 ext->weave_warp || ext->weft_finish || ext->weft_anisotropy!=0.f ||
                 ext->sheer ||
                 ext->fiber_tt || ext->fiber_tint || ext->diffuse_trans_color);
}
static inline bool pt_has_sheer_cover(const World *w) {
  for (unsigned j=0;j<w->count;j++) {
    const Object *o=w->objects+j;
    if (o->m.finish.w==0.f && o->m.medium.w<=1.f && o->ext &&
        (o->ext->sheer&(uint32_t)BS_MAT_EXT_SHEER_COVER_MASK)!=0u) return true;
  }
  return false;
}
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
// The shutter times that the pixels of a frame share; moments.h.
enum { MomentMost=256 };
typedef struct {
  unsigned tile,samples; // tile x tile pixels take turns; 0 when each sample draws its own time
  float time[MomentMost]; // by sample, then by place in the tile
} Moments;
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
  size_t nodes,words,vertices,sky,texels,light_tree_words,sphere_nodes,sphere_words,me_words;
  unsigned rows;
  // `triangles` adds the vertex triples that hardware ray queries look up.
  bool paged,triangles,mat_ext,fog_air_ext;
} Layout;

// One lamp as lamp_pick.h prepares it.
enum { LampPicks=16 };
typedef struct {
  float center[3],r2;
  float z[3],cos_e;
  float flux,cos_outer,cos_in,pmf;
  float x[3]; uint32_t kind; // of a point light, x[0] is its softening
  float y[3],back; // how far it reaches behind its own plane
  uint32_t id,spare[3];
} LampPick;
// film.wgsl.inc. Chunks use aligned uniform offsets, not queue writes to
// one address between commands in a single submission. The Vulkan tracer has
// its own, shorter Batch in ../packet_layout.h; no file includes both.
typedef struct {
  float camera[CameraWords];
  uint32_t width,height,top,lights,origin,rows,first,end,sky,light_tree,sw,sh,mode;
  float env_p;
  uint32_t backdrop,di_base,di_origin,di_rows,di_fields,cells,iteration,panes;
  uint32_t stellar,draws,orbit,count,coal,clusters;
  V4 domain;
  float map_pitch;
  uint32_t pilots,mists;
  float contact_range,contact_loss;
  float fog_sun_inscatter,fog_anisotropy;
  uint32_t ext_base; // packet_mat_ext.h: where the material extensions start in the indices, or 0
  V4 fog0,fog1,glass;
  uint32_t tile,place; // moments.h: this dispatch draws every tile-th pixel, from `place`
  float moment;
  uint32_t dispersion;
  float distant_mass,finite_mass,spares[2];
  LampPick lamp[LampPicks];
} Batch;
// Above the ray mask in DrawPacket.mask: the hull of a Medium3D in open air, the matte_group, the 1-based Medium3D,
// and the dielectric_priority in the top byte.
enum { MaskMatte=8, MaskHull=1<<11, MaskMedium=12, MaskPriority=24 };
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
static_assert(sizeof(LampPick)==96 && sizeof(Batch)==560+96*LampPicks && offsetof(Batch,lamp)==560);
static_assert( offsetof(Batch,sw)==360 && offsetof(Batch,backdrop)==376 && offsetof(Batch,domain)==432 && offsetof(Batch,fog0)==480);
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
// Without a plan, checks only what the scene uses: that needs no device.
const char *pt_layout(const Exposure *e,size_t storage,bool triangles,Layout *plan);
// With `moving`, rigid parts in motion are traced in hardware too.
bool pt_split(World *w,bool moving);
void pt_query_clear(TraceBuffers *b);
// One structure for each of the moments; without them, one for the parts that stand still.
const char *pt_query(Compute *g,TraceBuffers *b,const World *w,const Moments *m,Extras *extra);
void pt_query_at(TraceBuffers *b,unsigned moment);
const char *pt_pack(Compute *gpu,TraceBuffers *b,const World *w,const Layout *plan,Batch *batch);
#pragma GCC visibility pop
