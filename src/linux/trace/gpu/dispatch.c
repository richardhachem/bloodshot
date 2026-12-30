// No adapter or shader entry depends on film identity. The packet selects
// work; explicit requests always return failures rather than CPU stand-ins.
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "packet.h"
#include "lamps.h"
#include "moments.h"
#include "../catcher.h"
#include "tile_policy.h"
#include "../mat_ext.h"
#include "../../gpu_cards.h"
#include "../../rows.h"
#include <stdatomic.h>
#include <stdio.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "../../../win/compat.h"
#else
#include <pthread.h>
#include <time.h>
#endif

static const char tables[]={
#embed "tables.wgsl.inc"
,0};
static const char pages[]={
#embed "pages.wgsl.inc"
,0};
static const char hearth[]={
#embed "plume.wgsl.inc"
,0};
static const char volume[]={
#embed "volume.wgsl.inc"
,0};
// The same names for a scene without Medium3D.
static const char empty[]=
  "const hasVolume=false;fn mediumId(obj:u32)->u32 {return 0u;}\n"
  "fn volumeShadow(r:Ray,span:vec2f,time:f32,owner:u32,step:u32,murk:Murk)->vec3f {return vec3f(1);}\n"
  "fn walkVolume(v:ptr<function,VolumePath>,owner:u32,reach:f32,time:f32,n:Net,key:u32,first:bool,terminal:bool) {}\n"
  "fn volumeFrost(obj:u32,p:vec3f,facet:vec3f,time:f32)->f32 {return 1.;}\n";
static const char query[]={
#embed "query.wgsl.inc"
,0};
static const char cloth[]={
#embed "cloth.wgsl.inc"
,0};
// The same names for a scene without a Weave, fuzz masks or specular_aa.
static const char bare[]=
  "const hasCloth=false;struct Cloth {on:bool, fiber:bool, fwd:vec2f,}\n"
  "struct Tint {specular:vec3f, tail:f32, d0:f32, wet:f32, coat:f32,}\n"
  "struct ClothGloss {pdf:f32, gloss:vec3f, scale:vec3f,}\n"
  "fn clothOn(id:u32)->bool {return false;}\n"
  "fn clothForward(id:u32)->vec2f {return vec2f(0);}\n"
  "fn clothAa(id:u32)->f32 {return 0.;}\n"
  "fn triScale(id:u32)->f32 {return 0.;}\n"
  "fn wetMesh(id:u32)->bool {return false;}\n"
  "fn clothMasks(id:u32)->vec4u {return vec4u(0);}\n"
  "fn weftRough(id:u32)->f32 {return 0.;}\n"
  "fn tapAlpha(on:bool) {}\n"
  "fn texelRgb(i:u32)->vec3f {return bitcast<vec4f>(texelAt(i)).xyz;}\n"
  "fn maskUv(ref0:u32,uv:UV,scale:f32)->UV {return uv;}\n"
  "fn clothMask(s:ptr<function,Surface>,id:u32,k:u32,texel:vec3f) {}\n"
  "fn clothFinish(l:ptr<function,Closure>,s:Surface,alpha:f32,aniso:f32,t:Tint)->vec3f {return vec3f(0);}\n"
  "fn clothGloss(l:Closure,d:vec3f,h:vec3f,p5:f32)->ClothGloss {return ClothGloss();}\n"
  "fn clothSample(l:Closure,z:f32,a:f32,b:f32)->vec3f {return vec3f(0);}\n"
  "fn forwardPdf(v:vec3f,d:vec3f,g:f32)->f32 {return 0.;}\n"
  "fn forwardSample(v:vec3f,g:f32,a:f32,b:f32)->vec3f {return vec3f(0);}\n"
  "fn sheerGap(h:Hit,d:vec3f,time:f32)->f32 {return 0.;}\n";
static const char triplanar[]={
#embed "triplanar.wgsl.inc"
,0};
// The same names for a scene that maps everything by mesh UVs.
static const char unwrapped[]=
  "const hasTri=false;struct Planes {on:bool, w:vec3f,}\n"
  "fn planes(p:vec3f,n:vec3f,scale:f32,pitch:f32,mirrored:bool)->Planes {return Planes();}\n"
  "fn planeUv(t:Planes,k:u32,index:f32,color:bool,mirrored:bool)->UV {return UV();}\n"
  "fn planeBend(t:Planes,k:u32,slope:vec2f)->vec3f {return vec3f(0);}\n";
static const char weather[]={
#embed "weather.wgsl.inc"
,0};
static const char fresh[]=
  "const hasWeather=false;\n"
  "fn weathered(id:u32)->bool {return false;}\n"
  "fn weather(s:ptr<function,Surface>,bump:ptr<function,vec3f>,id:u32,p:vec3f,n:vec3f,pitch:f32) {}\n"
  "fn corners(s:ptr<function,Surface>,id:u32,time:f32,seed:u32,depth:u32) {}\n";
static const char kernels[]={
#embed "film.wgsl.inc"
,
#embed "hit.wgsl.inc"
,
#embed "alpha.wgsl.inc"
,
#embed "detail.wgsl.inc"
,
#embed "texture.wgsl.inc"
,
#embed "air.wgsl.inc"
,
#embed "coat.wgsl.inc"
,
#embed "fiber.wgsl.inc"
,
#embed "fuzz.wgsl.inc"
,
#embed "closure.wgsl.inc"
,
#embed "corona.wgsl.inc"
,
#embed "stellar.wgsl.inc"
,
#embed "aperture.wgsl.inc"
,
#embed "light.wgsl.inc"
,
#embed "thermal.wgsl.inc"
,
#embed "pane.wgsl.inc"
,
#embed "catcher.wgsl.inc"
,
#embed "reuse.wgsl.inc"
,
#embed "probes.wgsl.inc"
,
#embed "path.wgsl.inc"
,
#embed "pixel.wgsl.inc"
,0};
static const char rays[]={
#embed "shafts.wgsl.inc"
,0};

enum { MapsOn=1, GlossOn=2, GlassOn=4, DetailOn=8, CoatOn=16, AirOn=32, DiOn=64, GridOn=128,
       PaneOn=256, StarOn=512, PaintOn=1024, LocalOn=2048, SkinOn=4096, FiberOn=8192, FuzzOn=16384, PomOn=32768, Paged=65536,
           FireOn=131072, MediaOn=262144, QueryOn=524288, FilmOn=1048576, PrioOn=2097152, VolumeOn=4194304,
           MotionOn=8388608, CatcherOn=16777216,
       AlphaOn=1<<25, ClothOn=1<<26, SheerOn=1<<27, TriOn=1<<28, WeatherOn=1<<29, MeanOn=1<<30, Cache=12, HeadBytes=1024 };
typedef struct {
  uint64_t used;
  unsigned key;
  WGPUComputePipeline path,seed,bake,shafts;
} Kernels;
typedef struct {
  WGPUDevice device;
  uint64_t stamp;
  Kernels cache[Cache];
  Storage tables;
} SharedCache;
static pthread_once_t cache_once=PTHREAD_ONCE_INIT;
static pthread_key_t cache_key;
static bool cache_key_ok;
static void cache_clear(SharedCache *sc) {
  for (unsigned i=0;i<Cache;i++) {
    if (sc->cache[i].path) wgpuComputePipelineRelease(sc->cache[i].path);
    if (sc->cache[i].seed) wgpuComputePipelineRelease(sc->cache[i].seed);
    if (sc->cache[i].bake) wgpuComputePipelineRelease(sc->cache[i].bake);
    if (sc->cache[i].shafts) wgpuComputePipelineRelease(sc->cache[i].shafts);
    sc->cache[i]=(Kernels){0};
  }
  bs_release(&sc->tables);
  sc->device=NULL;
  sc->stamp=0;
}
static void cache_drop(void *ptr) {
  SharedCache *sc=ptr;
  if (!sc) return;
  cache_clear(sc);
  free(sc);
}
static void cache_init_key(void) { cache_key_ok=pthread_key_create(&cache_key,cache_drop)==0; }
// Mirrors bs_compute()'s per-thread device lifetime while releasing cached
// pipelines and LUT storage on thread exit or when the device handle changes.
static SharedCache *cache_get(WGPUDevice device) {
  pthread_once(&cache_once,cache_init_key);
  if (!cache_key_ok) return NULL;
  SharedCache *sc=pthread_getspecific(cache_key);
  if (!sc) {
    sc=calloc(1,sizeof *sc);
    if (!sc) return NULL;
    if (pthread_setspecific(cache_key,sc)!=0) { free(sc); return NULL; }
  }
  if (sc->device!=device) { cache_clear(sc); sc->device=device; }
  return sc;
}

static unsigned capability(const Exposure *e) {
  const World *w=e->world;
  const float *c=w->c;
  unsigned key=0;
  if (c[BS_CAM_DI_CANDIDATES]) key|=DiOn;
  if (c[BS_CAM_PROBE_ITERS]) key|=GridOn;
  if (w->mists || w->contact_range || w->fog0.x>0.f) key|=LocalOn;
  if (c[BS_CAM_AIR_SIGMA_S] || c[BS_CAM_AIR_SIGMA_A]) key|=AirOn;
  for (unsigned j=0;j<w->count;j++) {
    const Material *m=&w->objects[j].m;
    const BsMatExt *ext=m->finish.w ? NULL : w->objects[j].ext;
    if (pt_cloth_on(ext)) {
      key|=ClothOn|GlossOn;
      if (ext->weave_warp || ext->present_bits) key|=MapsOn;
      if (pt_cloth_planes(ext)) key|=TriOn;
      if (ext->weather_flags&BS_WEATHER_SURFACE_MASK) key|=WeatherOn;
      if (ext->present_bits&(1u<<BS_MAT_EXT_FUZZ_WEIGHT)) key|=FuzzOn;
      if (ext->sheer&BS_MAT_EXT_SHEER_COVER_MASK) key|=SheerOn;
    }
    if (w->bank->meshes[w->objects[j].mesh].span.count&PaintBit) key|=PaintOn;
    if (m->finish.w==BS_DRAW_FOG) continue;
    if (m->finish.w==BS_DRAW_PLUME) { key|=FireOn; continue; }
    if (m->finish.w==BS_DRAW_STAR) key|=StarOn;
    if (m->finish.w==BS_DRAW_OPTICAL_SHELL) key|=PaneOn;
    if (m->finish.w==BS_DRAW_INSTANCE && ((uint32_t)m->origin.w&BS_DRAW_TRANSPARENT_SHADOWS_BIT)) key|=PaneOn;
    if (m->finish.w==BS_DRAW_PANE) {
      key|=PaneOn;
      if (m->maps.z) key|=MapsOn;
      continue;
    }
    if ((m->finish.w==BS_DRAW_SPOT || m->finish.w==BS_DRAW_POINT_LIGHT) && m->lamp.y) key|=MapsOn;
    if (m->finish.w>0) continue;
    if (m->finish.y || m->detail.w || m->x.w || m->z.w || (!m->finish.w && m->lamp.x)) key|=DetailOn;
    if (!m->finish.w && m->finish.x) key|=GlossOn|CoatOn;
    if (m->close_z.w>0 || peak(m->media.xyz)>0) key|=SkinOn;
    if (!m->finish.w && m->cone.w==6) key|=FiberOn;
    if (!m->finish.w && m->fuzz.w>0) key|=FuzzOn;
    if (!m->finish.w && m->aux_maps.z>0 && m->aux_maps.w>0) key|=PomOn;
    if (!m->finish.w && (m->film.w!=1 || m->emit.w || m->base.w>0 || m->pbr.z!=0)) key|=GlossOn;
    uint8_t prio=pt_obj_prio(w->objects+j);
    if (prio) key|=PrioOn;
    if (pt_obj_is_dielectric(w->objects+j,prio)) key|=GlassOn;
    if (m->maps.x || m->maps.y || m->maps.z || m->pbr.x || m->pbr.y || m->pbr.z ||
        m->y.w || m->scatter.w ||
        (m->finish.w==BS_DRAW_INSTANCE && (m->aux_maps.x || m->aux_maps.y || m->aux_maps.z)) ||
        (m->finish.w==BS_DRAW_REGOLITH && m->lamp.y)) key|=MapsOn;
  }
  if (e->control&Generic) key|=(Paged-1)|MotionOn;
  if (w->alpha) key|=AlphaOn;
  if (e->media) key|=MediaOn;
  if (w->mediums) key|=VolumeOn;
  if (e->film) key|=FilmOn;
  if (e->mean_guides) key|=MeanOn;
  if (e->caught) key|=CatcherOn;
  if (e->groups) key|=LampsOn;
  return key;
}
// What the shader's own traversal and moving transforms are for. A scene that holds
// still under hardware ray queries leaves both out: a third of the compile time.
static bool moves(const World *w,bool queries) {
  for (unsigned j=0;j<w->count;j++) {
    const Object *o=w->objects+j;
    if (o->moves || o->canopy || o->m.close_origin.w!=0 || (queries && o->rope) ||
        (w->bank->meshes[o->mesh].span.count&MotionBit)) return true;
  }
  return false;
}
// Monotonic wall clock, to size the next GPU submission under the OS watchdog
// and to report how long a shader took. Never feeds sample indices, RNG, or pixel values.
static double now_ms(void) {
#ifdef _WIN32
  LARGE_INTEGER freq,counter;
  if (!QueryPerformanceFrequency(&freq) || freq.QuadPart<=0 || !QueryPerformanceCounter(&counter))
    return NAN;
  return ((double)counter.QuadPart/(double)freq.QuadPart)*1000.0;
#else
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC,&ts)!=0) return NAN;
  return (double)ts.tv_sec*1000.0+(double)ts.tv_nsec*1e-6;
#endif
}
// A bounded LRU of entry points. A generic spatial PSO may include grid
// and DI code but must never issue or compile these passes on an empty grid.
static Kernels *compile(Compute *g,SharedCache *sc,unsigned key,bool seed,bool bake,bool shafts) {
  Kernels *p=sc->cache;
  for (unsigned i=0;i<Cache;i++) {
    Kernels *k=sc->cache+i;
    if (k->key==key && k->used) { p=k; break; }
    if (k->used<p->used) p=k;
  }
  if (p->key!=key) {
    if (p->path) wgpuComputePipelineRelease(p->path);
    if (p->seed) wgpuComputePipelineRelease(p->seed);
    if (p->bake) wgpuComputePipelineRelease(p->bake);
    if (p->shafts) wgpuComputePipelineRelease(p->shafts);
    *p=(Kernels){.key=key};
  }
  p->used=++sc->stamp;
  if (!p->path || (seed && !p->seed) || (bake && !p->bake) || (shafts && !p->shafts)) {
    static const char *const flags[]={"Maps","Gloss","Glass","Detail","Coat","Air","DI","Grid","Pane","Star","Paint","Local",
        "Skin","Fiber","Fuzz","Pom"};
    const char *thermal=key&FireOn ? hearth : "const hasFire=false;fn sampleVolume(p:vec3f)->vec4f {return vec4f(0); }\n";
    const char *yarns=key&ClothOn ? cloth : bare,*axes=key&TriOn ? triplanar : unwrapped,*air=key&WeatherOn ? weather : fresh;
    const char *murk=key&VolumeOn ? volume : empty,*apart=key&LampsOn ? lamps : together;
    const char *media_hdr=key&MediaOn ? "const hasMedia=true;\n" : "const hasMedia=false;\n";
    const char *film_hdr=key&CatcherOn ? "const hasFilm=true;\nconst hasCatcher=true;\n" :
      key&FilmOn ? "const hasFilm=true;\nconst hasCatcher=false;\n" : "const hasFilm=false;\nconst hasCatcher=false;\n";
    const char *header=key&Paged ? pages : tables;
    // WGSL wants its enable directives before any declaration.
    const char *walk=key&QueryOn ? query :
      "fn hardware(r:Ray,mask:u32,start:f32,end:f32,cover:u32)->Hit {return Hit(end,vec2f(0),none,none);}\n";
    const char *const parts[]={thermal,yarns,axes,air,murk,apart,media_hdr,header,walk};
    size_t size=HeadBytes+sizeof kernels+sizeof rays;
    for (unsigned i=0;i<sizeof parts/sizeof parts[0];i++) size+=strlen(parts[i]);
    char *source=malloc(size);
    if (!source) return NULL;
    int n=snprintf(source,HeadBytes,"%s%sconst hasQuery=%s;\nconst hasMotion=%s;\nconst hasPrio=%s;\n"
                   "const hasAlpha=%s;\nconst hasSheer=%s;\nconst meanGuides=%s;\n",
                   key&QueryOn ? "enable wgpu_ray_query;\n" : "",film_hdr,key&QueryOn ? "true" : "false",
                   key&MotionOn ? "true" : "false",key&PrioOn ? "true" : "false",
                   key&AlphaOn ? "true" : "false",key&SheerOn ? "true" : "false",
                   key&MeanOn ? "true" : "false");
    for (unsigned i=0;i<sizeof flags/sizeof flags[0];i++) {
      int written=snprintf(source+n,HeadBytes-n,"const has%s=%s;\n",flags[i],key&(1u<<i) ? "true" : "false");
      if (written<0 || n+written>=HeadBytes) { free(source); return NULL; }
      n+=written;
    }
    size_t pos=(size_t)n;
    for (unsigned i=0;i<sizeof parts/sizeof parts[0];i++) {
      size_t length=strlen(parts[i]);
      memcpy(source+pos,parts[i],length);
      pos+=length;
    }
    memcpy(source+pos,kernels,sizeof kernels);
    if (shafts) memcpy(source+pos+sizeof kernels-1,rays,sizeof rays);
    // The driver takes seconds for each, so compile only what this frame dispatches.
    const char *entries[4];
    WGPUComputePipeline *slots[4],made[4];
    unsigned count=0;
    if (!p->path) { entries[count]="trace"; slots[count++]=&p->path; }
    if (seed && !p->seed) { entries[count]="seed"; slots[count++]=&p->seed; }
    if (bake && !p->bake) { entries[count]="bake"; slots[count++]=&p->bake; }
    if (shafts && !p->shafts) { entries[count]="shafts"; slots[count++]=&p->shafts; }
    double start=now_ms();
    bool ok=bs_kernels(g,source,key&QueryOn,entries,made,count);
    free(source);
    if (!ok) return NULL;
    for (unsigned j=0;j<count;j++) *slots[j]=made[j];
    if (getenv("BLOODSHOT_GPU_INFO"))
      fprintf(stderr,"trace: prepared variant=%u, %u entry points in %.1f s\n",key,count,(now_ms()-start)*1e-3);
  }
  if (!sc->tables.size) {
    size_t bytes;
    const void *lut=pt_energy(&bytes);
    unsigned char *tables=malloc(sizeof pt_sobol+bytes);
    if (!tables) return NULL;
    memcpy(tables,pt_sobol,sizeof pt_sobol);
    memcpy(tables+sizeof pt_sobol,lut,bytes);
    bool ok=bs_upload(g,&sc->tables,tables,sizeof pt_sobol+bytes);
    free(tables);
    if (!ok) return NULL;
  }
  return p;
}
typedef struct {
  const Exposure *e;
  const Pixel *in;
  // Pixels in the strip, its first pixel in the image, then the eye media, catcher and light group planes.
  size_t size,offset,media,caught,lamps;
  unsigned count;
  bool split;
  atomic_size_t bad; // first pixel with an impossible sample count, or SIZE_MAX
} Strip;
static void unpack(void *ptr,unsigned y) {
  Strip *s=ptr;
  const Exposure *e=s->e;
  for (size_t j=(size_t)y*e->width,end=j+e->width;j<end;j++) {
    const Pixel *p=s->in+j;
    size_t at=s->offset+j;
    if (!p->samples || p->samples>s->count) {
      size_t first=atomic_load_explicit(&s->bad,memory_order_relaxed);
      while (j<first && !atomic_compare_exchange_weak_explicit(&s->bad,&first,j,memory_order_relaxed,memory_order_relaxed)) {}
      return;
    }
    V4 glossy=s->split ? s->in[s->size+j].total : (V4){0};
    if (s->split && e->glossy) { e->output[at]=p->total; e->glossy[at]=glossy; }
    else e->output[at]=s->split ? p->total+glossy : p->total;
    if (e->film) {
      const Pixel *gp=s->in+s->size+j;
      e->film[at]=s->split ? (PtFilm){gp->worst.w,sat(gp->next.w)} : (PtFilm){p->total.w,sat(p->second)};
    }
    if (e->caught) {
      V4 sum=s->in[s->caught+j].total;
      e->caught[at]=(PtCatch){.share=sum.x/p->samples,.open=sum.y,.lost=sum.z,.power=sum.w};
    }
    if (e->groups) e->groups[at]=pt_lamps(s->in+s->lamps+j,s->in+s->lamps+s->size+j);
    if (e->media) {
      const Pixel *mp=s->in+s->media+j;
      e->media[at]=(PtMedia){mp->total.xyz,mp->normal_z.xyz,mp->tint_rough.xyz};
    }
    if (e->budget) {
      Guide *guide=e->guide+at;
      if (guide->id!=p->id) { guide->id=UINT32_MAX-1; guide->tint=rgb(1); }
    } else if (e->guide) e->guide[at]=(Guide){.normal=p->normal_z.xyz,.tint=p->tint_rough.xyz,
                 .local=rgb(0),.z=p->normal_z.w,.rough=p->tint_rough.w,.id=p->id,.second=p->second};
  }
}
// Adds the paged tables, and returns the bindings that they take.
static unsigned bind_pages(const TraceBuffers *b,Extras *extra) {
  WGPUTextureView views[]={b->nodes.view,b->indices.view,b->vertices.view,b->atlas.view};
  for (unsigned j=0;j<4;j++) {
    WGPUBindGroupEntry entry=WGPU_BIND_GROUP_ENTRY_INIT;
    entry.binding=2+j;
    entry.textureView=views[j];
    extra->entries[extra->count++]=entry;
  }
  return 0x3c;
}
static const char *trace(Compute *g,TraceBuffers *b,unsigned key,Exposure *e,const Layout *layout,const Moments *moments) {
  const float *c=e->world->c;
  unsigned passes=(unsigned)c[BS_CAM_PROBE_ITERS];
  SharedCache *sc=cache_get(g->device);
  Kernels *psos=sc ? compile(g,sc,key,c[BS_CAM_DI_CANDIDATES] && (e->world->light_count || e->world->dome),passes>0,
                             pt_has_shafts(e->world)) : NULL;
  if (!psos) return "cannot initialize wgpu tracer";
  Batch packet={.width=e->width,.height=e->height,.mode=e->control,.panes=e->world->panes};
  bs_push(g);
  const char *err=pt_pack(g,b,e->world,layout,&packet);
  if (!bs_pop(g)) {
    b->bank_version=b->maps_version=0;
    return "cannot upload wgpu trace tables";
  }
  if (err) return err;
  const World *w=e->world;
  unsigned count=pt_most_samples(w);
  packet.orbit=w->orbit ? (uint32_t)(w->orbit-w->objects) : UINT32_MAX;
  packet.draws=w->count;
  packet.stellar=w->stellar;
  packet.count=count;
  // Bound the command workload as well as storage. A chunk resumes the
  // exact previous sums in increasing Sobol order, independent of tiling.
  unsigned max_rows=0,max_group=0;
  pt_tile_budget(e->width,layout->rows,pt_adapter_is_integrated(g->adapter),&max_rows,&max_group);
  PtBatchPacer pacer;
  pt_pacer_init(&pacer,e->width,max_rows,count && count<max_group ? count : max_group,g->software);
  // Reserve a full interior tile including both halos before writing the
  // probe lattice: a later reallocation would discard the first tile's bake.
  packet.rows=max_rows;
  packet.origin=lo(6,e->height-max_rows);
  size_t full=pt_tile(e,&packet);
  if (!bs_reserve(g,&b->aux,full,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst))
    return "cannot allocate wgpu path fields";
  Extras extra={0};
  err=pt_volume(g,b,w,&packet,&extra);
  if (!err && key&QueryOn) err=pt_query(g,b,w,moments,&extra);
  if (!err) err=pt_cloth(g,b,w,&packet);
  if (err) return err;
  // Keep Pixel at 96 bytes: store the optional glossy lobe plane right after
  // the diffuse strip, and the optional eye-media AOV plane right after that.
  bool split=c[BS_CAM_DENOISE_PASSES]!=0;
  bool media=e->media!=NULL;
  size_t media_plane=split ? 2 : 1;
  size_t caught_plane=media_plane+(media ? 1 : 0);
  size_t lamp_plane=caught_plane+(e->caught ? 1 : 0);
  size_t planes=lamp_plane+(e->groups ? LampPlanes : 0);
  size_t n=(size_t)max_rows*e->width*planes*sizeof(Pixel);
  if (!bs_reserve(g,&b->result,n,WGPUBufferUsage_Storage|WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst) ||
      !bs_reserve(g,&b->read,n,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst))
    return "cannot allocate wgpu path pixels";
  WGPULimits limits=WGPU_LIMITS_INIT;
  uint32_t ubo_align=wgpuDeviceGetLimits(g->device,&limits)==WGPUStatus_Success
                     ? limits.minUniformBufferOffsetAlignment : 0u;
  size_t batch_stride=pt_batch_stride(sizeof(Batch),ubo_align);
  // Slot 0 holds the DI seed packet and each sequentially drained path batch;
  // slots 1..passes hold the probe-bake iterations recorded in one submission.
  // With shared moments, each dispatch of a batch has a slot (no probes then).
  size_t slots=hi(1u+passes,max_group*moments->tile*moments->tile);
  if (!batch_stride || slots>SIZE_MAX/batch_stride) return "cannot allocate wgpu batch uniforms";
  size_t batch_bytes=slots*batch_stride;
  // Only an uneven sample budget is uploaded; results are read in place.
  Pixel *budget=e->budget ? malloc((size_t)max_rows*e->width*sizeof(Pixel)) : NULL;
  if (!bs_reserve(g,&b->batch,batch_bytes,WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst)) {
    free(budget); return "cannot allocate wgpu batch uniforms";
  }
  uint8_t *batch=passes ? calloc(passes,batch_stride) : NULL;
  if ((e->budget && !budget) || (passes && !batch)) {
    free(budget);
    free(batch);
    return "cannot allocate wgpu readback";
  }
  unsigned mask=0x1ff;
  if (layout->paged) mask&=~bind_pages(b,&extra);
  // The seed pass casts no shadows, so its layout has no Medium3D volume.
  Extras seeds={0};
  for (unsigned j=0;j<extra.count;j++)
    if (!(key&VolumeOn) || (extra.entries[j].binding!=9 && extra.entries[j].binding!=10))
      seeds.entries[seeds.count++]=extra.entries[j];
  unsigned strips=0,batches=0;
  unsigned seen_min_rows=0,seen_max_rows=0,seen_min_spp=0,seen_max_spp=0;
  double peak_ms=0.0;
  for (unsigned y=0;y<e->height;) {
    packet.rows=pt_pacer_begin_strip(&pacer,e->height-y);
    packet.origin=y;
    if (pt_tile(e,&packet)>full) { err="invalid wgpu reservoir halo"; break; }
    size_t size=(size_t)e->width*packet.rows;
    size_t offset=(size_t)y*e->width;
    bs_push(g);
    if (e->backdrop) {
      wgpuQueueWriteBuffer(g->queue,b->aux.handle,(size_t)packet.backdrop*sizeof(V4),e->backdrop+4ull*offset,
                           size*sizeof(V4));
    }
    if (!y && passes) {
      for (unsigned j=0;j<passes;j++) {
        packet.iteration=j;
        memcpy(batch+(size_t)j*batch_stride,&packet,sizeof(Batch));
      }
      wgpuQueueWriteBuffer(g->queue,b->batch.handle,batch_stride,batch,(size_t)passes*batch_stride);
    }
    if (packet.di_fields) {
      packet.first=0;
      packet.end=pt_pacer_next_spp(&pacer,count);
      wgpuQueueWriteBuffer(g->queue,b->batch.handle,0,&packet,sizeof(Batch));
    }
    if (e->budget) {
      memset(budget,0,size*sizeof(Pixel));
      for (size_t i=0;i<size;i++)
        budget[i].samples=e->budget[offset+i];
      wgpuQueueWriteBuffer(g->queue,b->result.handle,0,budget,size*sizeof(Pixel));
    }
    WGPUCommandEncoder enc=wgpuDeviceCreateCommandEncoder(g->device,NULL);
    Binding args[]={{b->batch,0},{b->objects,0},{b->nodes.buffer,0},{b->indices.buffer,0},
                    {b->vertices.buffer,0},{b->atlas.buffer,0},{sc->tables,0},{b->result,0},{b->aux,0}};
    bool ok=enc!=NULL;
    const Pixel *in=NULL;
    // Zero the primary plane so a silently dropped or killed dispatch on a
    // later strip reads back samples==0 instead of recycling the prior strip.
    if (ok && !e->budget)
      wgpuCommandEncoderClearBuffer(enc,b->result.handle,0,size*sizeof(Pixel));
    // Each compute pass ends before the next reads its immutable result.
    // Prepasses don't bind the path output (binding 7).
    unsigned input_mask=mask&~(1u<<7);
    if (!y) for (unsigned j=0;ok && j<passes;j++) {
      args[0].offset=(1u+(size_t)j)*batch_stride;
      args[0].storage.size=args[0].offset+sizeof(Batch);
      ok=bs_dispatch_inputs(g,enc,psos->bake,args,input_mask,&extra,((unsigned)c[BS_CAM_PROBE_W]+3)/4,
                          ((unsigned)c[BS_CAM_PROBE_H]+3)/4,((unsigned)c[BS_CAM_PROBE_D]+3)/4);
    }
    if (ok && packet.di_fields) {
      args[0].offset=0;
      args[0].storage.size=sizeof(Batch);
      ok=bs_dispatch_inputs(g,enc,psos->seed,args,input_mask,&seeds,(e->width+7)/8,(packet.di_rows+7)/8,1);
    }
    // Submit and drain between sample batches so a high-spp tile never holds a
    // single command buffer past the OS GPU watchdog (Windows TDR / Linux DRM).
    if (ok && count && ((!y && passes) || packet.di_fields)) ok=bs_flush(g,&enc);
    for (unsigned first=0;ok && first<count;) {
      unsigned step=pt_pacer_next_spp(&pacer,count-first);
      packet.first=first;
      packet.end=first+step;
      // Each path batch runs in its own drained submission, so slot 0 is idle.
      ok=pt_send(g,enc,psos->path,b,packet,args,mask,&extra,moments,batch_stride);
      if (!ok) break;
      double t0=pacer.adaptive ? now_ms() : 0.0;
      if (packet.end<count) ok=bs_flush(g,&enc);
      else ok=(in=bs_map(g,enc,b->result,b->read,size*planes*sizeof(Pixel)))!=NULL;
      if (ok && pacer.adaptive) {
        double dt=now_ms()-t0;
        if (isfinite(dt) && dt>peak_ms) peak_ms=dt;
        pt_pacer_record(&pacer,packet.rows,step,dt);
      }
      if (!seen_min_spp || step<seen_min_spp) seen_min_spp=step;
      if (step>seen_max_spp) seen_max_spp=step;
      batches++;
      first=packet.end;
    }
    if (ok && !count) ok=(in=bs_map(g,enc,b->result,b->read,size*planes*sizeof(Pixel)))!=NULL;
    if (enc) wgpuCommandEncoderRelease(enc);
    if (!bs_pop(g) || !ok) {
      if (in) bs_unmap(b->read);
      err=PT_WGPU_DISPATCH_FAILED;
      break;
    }
    Strip strip={.e=e,.in=in,.size=size,.offset=offset,.media=media_plane*size,.caught=caught_plane*size,
                 .lamps=lamp_plane*size,.count=count,.split=split};
    atomic_init(&strip.bad,SIZE_MAX);
    bs_rows(packet.rows,unpack,&strip);
    size_t bad=atomic_load_explicit(&strip.bad,memory_order_relaxed);
    uint32_t samples=bad<size ? in[bad].samples : 0;
    bs_unmap(b->read);
    if (bad<size) {
      // Drain pending callbacks so device loss or a late driver error is not
      // masked as an incomplete tile.
      wgpuDevicePoll(g->device,true,NULL);
      if (g->instance) wgpuInstanceProcessEvents(g->instance);
      bs_push(g);
      if (!bs_pop(g) || g->error[0]) {
        err=PT_WGPU_DISPATCH_FAILED;
      } else {
        static _Thread_local char tile_err[256];
        pt_format_incomplete_tile(tile_err,sizeof tile_err,y,e->width,bad,samples,count);
        err=tile_err;
      }
      break;
    }
    if (!seen_min_rows || packet.rows<seen_min_rows) seen_min_rows=packet.rows;
    if (packet.rows>seen_max_rows) seen_max_rows=packet.rows;
    strips++;
    y+=packet.rows;
  }
  if (!err && split && e->glossy) e->has_glossy=true;
  if (!err && e->groups) e->has_groups=true;
  if (!err && getenv("BLOODSHOT_GPU_INFO")) {
    size_t table=b->nodes.capacity+b->indices.capacity+b->vertices.capacity+b->atlas.capacity;
    size_t allocated=sc->tables.size+b->batch.size+b->objects.size+b->result.size+b->read.size+b->aux.size;
    const Volume *v=&b->volume;
    size_t volume=8ull*v->width*v->height*v->depth;
    fprintf(stderr,"trace: wgpu %ux%u, %u spp, %u strips, %u batches (rows %u..%u, spp %u..%u, peak %.1f ms), "
            "variant=%u, DI=%u grids=%u, buffers=%zu B, pages=%zu B, volume=%zu B, "
            "geometry write=%zu B, atlas write=%zu B, moments=%u, rays=%s\n",
            e->width,e->height,count,strips,batches,seen_min_rows,seen_max_rows,seen_min_spp,seen_max_spp,peak_ms,
            key,packet.di_fields,passes,allocated+(layout->paged ? 0 : table),layout->paged ? table : 0,volume,
            b->vertices.written+b->nodes.written+b->indices.written,b->atlas.written,
            moments->samples*moments->tile*moments->tile,key&QueryOn ? "hardware" : "shader");
  }
  free(budget); free(batch);
  return err;
}
static atomic_flag fallback_noted=ATOMIC_FLAG_INIT;
static void note_cpu_fallback(const char *reason,const char *detail) {
  if (getenv("BLOODSHOT_GPU_INFO")) {
    if (detail && detail[0]) fprintf(stderr,"trace: CPU (%s: %s)\n",reason,detail);
    else fprintf(stderr,"trace: CPU (%s)\n",reason);
    return;
  }
  if (atomic_flag_test_and_set_explicit(&fallback_noted,memory_order_relaxed)) return;
  if (detail && detail[0])
    fprintf(stderr,"trace: falling back to CPU (%s: %s); set BLOODSHOT_TRACE=cpu to silence or BLOODSHOT_GPU_INFO=1 for details\n",
            reason,detail);
  else
    fprintf(stderr,"trace: falling back to CPU (%s); set BLOODSHOT_TRACE=cpu to silence or BLOODSHOT_GPU_INFO=1 for details\n",
            reason);
}
// An explicit request fails with the reason; auto renders on the CPU instead.
static const char *refuse(const char *err,bool force) {
  if (!force) { note_cpu_fallback(err,NULL); return NULL; }
  if (getenv("BLOODSHOT_GPU_INFO")) fprintf(stderr,"trace: failed (%s)\n",err);
  return err;
}
// wgpu-native 29 files most full allocations under validation, so go by the words.
static bool out_of_memory(const Compute *g) {
  return strstr(g->error,"Not enough memory left") || strstr(g->error,"Out of Memory");
}
const char *pt_gpu(Scene *s,Exposure *e,bool *active) {
  const char *mode=getenv("BLOODSHOT_TRACE");
  *active=false;
  if (mode && !strcmp(mode,"cpu")) return NULL;
  bool force=mode && !strcmp(mode,"wgpu");
  if (mode && !force && strcmp(mode,"auto")) return "BLOODSHOT_TRACE must be auto, cpu or wgpu";
  const char *err=pt_layout(e,0,false,NULL);
  if (err) return refuse(err,force);
  Compute *g=bs_compute();
  if (!g->device || g->software) {
    // BLOODSHOT_GPU names a card, so failing to open it is an error too.
    if (!force && (g->device || !bs_gpu_asked())) {
      if (!g->device) note_cpu_fallback("no hardware GPU adapter",g->error);
      else note_cpu_fallback("software adapter",g->adapter);
      return NULL;
    }
    if (!g->device) return g->error;
  }
  Layout layout;
  err=pt_layout(e,g->storage,false,&layout);
  if (err) return refuse(err,force);
  unsigned key=capability(e);
  if (!s->device) s->device=calloc(1,sizeof(TraceBuffers));
  if (!s->device) return "cannot allocate wgpu path state";
  Layout wide;
  Moments moments;
  pt_moments(e,&moments);
  if (g->queries && !pt_layout(e,g->storage,true,&wide)) {
    unsigned hard=key|(wide.paged ? Paged : 0)|(pt_split(e->world,moments.tile>0) ? QueryOn : 0);
    if (moves(e->world,hard&QueryOn)) hard|=MotionOn;
    err=trace(g,s->device,hard,e,&wide,&moments);
    if (!err) { *active=true; return NULL; }
    // Lost devices and full memory also fail below, with their own message.
    fprintf(stderr,"trace: hardware ray queries off (%s%s%s)\n",err,g->error[0] ? ": " : "",g->error);
    pt_query_clear(s->device);
    g->queries=false;
    g->error[0]=0;
  }
  if (layout.paged) key|=Paged;
  if (moves(e->world,false)) key|=MotionOn;
  err=trace(g,s->device,key,e,&layout,&moments);
  *active=!err;
  if (err && out_of_memory(g)) {
    snprintf(g->error,sizeof g->error,"out of GPU memory: %s",err);
    return refuse(g->error,force);
  }
  if (err && g->error[0]) {
    fprintf(stderr,"%s: %s\n",err,g->error);
    return g->error;
  }
  return err;
}
// The scene is packed again because the last trace may have been for another
// frame of a temporal merge. What the device already holds is not sent twice.
const char *pt_bind_shafts(Compute *g,Scene *s,const Exposure *e,Bound *out) {
  const World *w=e->world;
  TraceBuffers *b=s->device;
  Layout layout;
  bool wide=g->queries && !pt_layout(e,g->storage,true,&layout);
  const char *err=wide ? NULL : pt_layout(e,g->storage,false,&layout);
  if (err) return err;
  unsigned key=capability(e)|(layout.paged ? Paged : 0)|(wide && pt_split(e->world,false) ? QueryOn : 0);
  if (moves(w,key&QueryOn)) key|=MotionOn;
  SharedCache *sc=cache_get(g->device);
  Kernels *k=sc ? compile(g,sc,key,false,false,true) : NULL;
  if (!k) return "cannot compile them";
  *out=(Bound){.pipe=k->shafts};
  Batch *p=&out->packet;
  *p=(Batch){.width=e->width,.height=e->height,.mode=e->control,.panes=w->panes,.rows=1};
  bs_push(g);
  err=pt_pack(g,b,w,&layout,p);
  if (!bs_pop(g)) {
    b->bank_version=b->maps_version=0;
    return "cannot upload the scene";
  }
  if (err) return err;
  p->draws=w->count;
  if (!bs_reserve(g,&b->aux,pt_tile(e,p),WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst) ||
      !bs_reserve(g,&b->batch,sizeof(Batch),WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst)) return "no memory for the scene";
  // Smoke from a plume does not shade the shafts, on the CPU either.
  if (w->mediums) err=pt_media(g,b,w,p,&out->extra);
  if (!err && key&QueryOn) err=pt_query(g,b,w,NULL,&out->extra);
  if (!err) err=pt_cloth(g,b,w,p);
  if (err) return err;
  const Binding args[]={{b->batch,0},{b->objects,0},{b->nodes.buffer,0},{b->indices.buffer,0},{b->vertices.buffer,0},
                        {b->atlas.buffer,0},{0}};
  memcpy(out->args,args,sizeof args);
  out->args[8]=(Binding){b->aux,0};
  // An automatic layout has only what the shader reads: no sampling tables
  // here, and nothing in aux but the media and the cloth.
  out->mask=0x1ff&~(1u<<6)&~(key&(VolumeOn|ClothOn) ? 0 : 1u<<8);
  if (layout.paged) out->mask&=~bind_pages(b,&out->extra);
  return NULL;
}
