// Shader variants of the wgpu path tracer: their source, what a scene needs of it,
// and the per-thread cache of compiled entry points. Only dispatch.c includes this.
#pragma once

#include "../light_pick.h"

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
static const char hulls[]={
#embed "hull.wgsl.inc"
,0};
// The same names for a scene whose volumes, if any, have no hull.
static const char bodiless[]=
  "const hasHulls=false;const skipHulls=0u;fn isHull(id:u32)->bool {return false;}\n"
  "fn hullsAround(p:vec3f,mask:u32,time:f32)->MediumStack {return MediumStack();}\n"
  "fn solidAtHull(r:Ray,mask:u32,time:f32,h:Hit)->Hit {return h;}\n"
  "fn crossHull(h:Hit,r:Ray,mask:u32,time:f32,media:ptr<function,MediumStack>)->Ray {return r;}\n"
  "fn crossHullShadow(hit:u32,enter:bool,r:Ray,span:vec2f,time:f32,casing:u32,media:ptr<function,MediumStack>) {}\n";
// The same names for a scene without Medium3D.
static const char empty[]=
  "const hasVolume=false;fn mediumId(obj:u32)->u32 {return 0u;}\n"
  "fn volumeShadow(r:Ray,span:vec2f,time:f32,owner:u32,step:u32,murk:Murk)->vec3f {return vec3f(1);}\n"
  "fn walkVolume(v:ptr<function,VolumePath>,owner:u32,reach:f32,time:f32,n:Net,key:u32,first:bool,terminal:bool) {}\n"
  "fn volumeFrost(obj:u32,p:vec3f,facet:vec3f,time:f32)->f32 {return 1.;}\n";
static const char query[]={
#embed "query.wgsl.inc"
,0};
static const char spheres_wgsl[]={
#embed "spheres.wgsl.inc"
,0};
static const char spheres_stub[]={
#embed "spheres_stub.wgsl.inc"
,0};
static const char mat_ext_wgsl[]={
#embed "mat_ext.wgsl.inc"
,0};
static const char mat_ext_stub[]={
#embed "mat_ext_stub.wgsl.inc"
,0};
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
#embed "light_tree.wgsl.inc"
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

// Up to MatExtOn the bits are those of upstream, whose tests read them from the log.
enum : uint64_t {
  MapsOn=1ull, GlossOn=2ull, GlassOn=4ull, DetailOn=8ull, CoatOn=16ull, AirOn=32ull, DiOn=64ull, GridOn=128ull,
  PaneOn=256ull, StarOn=512ull, PaintOn=1024ull, LocalOn=2048ull, SkinOn=4096ull, FiberOn=8192ull, FuzzOn=16384ull, PomOn=32768ull,
  TriOn=1ull<<16, SpecAaOn=1ull<<17, AlphaOn=1ull<<18, HoldoutOn=1ull<<20, EnvLinearOn=1ull<<21, PrioOn=1ull<<22,
  Paged=1ull<<23, FireOn=1ull<<24, MediaOn=1ull<<25, VolumeOn=1ull<<26, HullsOn=1ull<<28,
  MatteOn=1ull<<30, FogAirExtOn=1ull<<31, SpheresOn=1ull<<33, MatExtOn=1ull<<34, // 32 is LampsOn in lamps.h
  QueryOn=1ull<<35, FilmOn=1ull<<36, MotionOn=1ull<<37, CatcherOn=1ull<<38, MeanOn=1ull<<39,
  PickOn=1ull<<42, TreeOn=1ull<<43,
};
enum { Cache=12, HeadBytes=1536 };
typedef struct {
  uint64_t used;
  uint64_t key;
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

#ifndef _WIN32
// The device goes away with its thread, and what it holds has to go first.
typedef struct BufNode {
  Scene *scene;
  TraceBuffers *buf;
  struct BufNode *next;
} BufNode;
static _Thread_local BufNode *tls_bufs;
static void table_clear(Table *t) {
  bs_release(&t->buffer);
  if (t->view) wgpuTextureViewRelease(t->view);
  if (t->texture) wgpuTextureRelease(t->texture);
  *t=(Table){0};
}
static void trace_buffers_clear(TraceBuffers *b) {
  if (!b) return;
  pt_query_clear(b);
  if (b->volume.sampler) wgpuSamplerRelease(b->volume.sampler);
  if (b->volume.view) wgpuTextureViewRelease(b->volume.view);
  if (b->volume.texture) wgpuTextureRelease(b->volume.texture);
  bs_release(&b->batch); bs_release(&b->objects);
  bs_release(&b->result); bs_release(&b->read); bs_release(&b->aux);
  table_clear(&b->nodes); table_clear(&b->indices);
  table_clear(&b->vertices); table_clear(&b->atlas);
  free(b->roots);
  *b=(TraceBuffers){0};
}
static void dispatch_release_tls(void) {
  while (tls_bufs) {
    BufNode *n=tls_bufs;
    tls_bufs=n->next;
    trace_buffers_clear(n->buf);
    if (n->scene && n->scene->device==n->buf) n->scene->device=NULL;
    free(n->buf);
    free(n);
  }
  if (cache_key_ok) {
    SharedCache *sc=pthread_getspecific(cache_key);
    if (sc) {
      pthread_setspecific(cache_key,NULL);
      cache_drop(sc);
    }
  }
}
#endif

static uint64_t capability(const Exposure *e) {
  const World *w=e->world;
  const float *c=w->c;
  uint64_t key=0;
  if (c[BS_CAM_DI_CANDIDATES]) key|=DiOn;
  if (c[BS_CAM_PROBE_ITERS]) key|=GridOn;
  if (w->mists || w->contact_range || w->fog0.x>0.f) key|=LocalOn;
  if (c[BS_CAM_AIR_SIGMA_S] || c[BS_CAM_AIR_SIGMA_A]) key|=AirOn;
  uint64_t total_draws=(uint64_t)w->count+w->sphere_clouds;
  for (uint64_t j=0;j<total_draws;j++) {
    const Object *o=w->objects+j;
    const Material *m=&o->m;
    const BsMatExt *me=m->finish.w ? NULL : o->ext;
    bool painted=j<w->count && ((o->canopy ? o->canopy : &w->bank->meshes[o->mesh])->span.count&PaintBit)!=0u;
    if (painted) key|=PaintOn;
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
    if (!m->finish.w && ((m->film.w!=1.f && m->surface.z>0.f) || m->emit.w || m->pbr.x!=0.f || m->pbr.z!=0.f ||
                         painted || (me && me->present_bits))) key|=GlossOn;
    if (me && j<w->count) {
      if ((me->weather_flags&BS_WEATHER_TRIPLANAR) && me->triplanar_scale>0.f) key|=TriOn;
      if (me->specular_aa>0.f) key|=SpecAaOn;
      if (me->sheer&BS_MAT_EXT_SHEER_COVER_MASK) key|=PaneOn;
    }
    if (pt_mat_ext_full(me)) {
      key|=MatExtOn;
      if (me->present_bits || me->weave_warp) key|=MapsOn;
      if (me->present_bits&BS_MAT_EXT_BIT_CLEARCOAT) key|=GlossOn|CoatOn;
      if (me->present_bits&BS_MAT_EXT_BIT_FUZZ_WEIGHT) key|=FuzzOn;
      if (me->present_bits&(BS_MAT_EXT_BIT_WEAR|BS_MAT_EXT_BIT_WEATHERING)) key|=DetailOn;
      if ((me->present_bits&BS_MAT_EXT_BIT_HEIGHT_SCALE) && m->aux_maps.z>0.f) key|=PomOn;
      if (me->weather_flags&(BS_WEATHER_MOTTLE|BS_WEATHER_TOP|BS_WEATHER_GRIME)) key|=DetailOn;
      if (me->fiber_tt&0x00ff00ffu) key|=GlossOn;
    }
    uint8_t prio=pt_obj_prio(o);
    if (prio) key|=PrioOn;
    if (pt_obj_is_dielectric(o,prio)) key|=GlassOn;
    if (m->maps.x || m->maps.y || m->maps.z || m->pbr.x || m->pbr.y || m->pbr.z ||
        m->y.w || m->scatter.w ||
        (m->finish.w==BS_DRAW_INSTANCE && (m->aux_maps.x || m->aux_maps.y || m->aux_maps.z)) ||
        (m->finish.w==BS_DRAW_REGOLITH && m->lamp.y)) key|=MapsOn;
  }
  if (!(key&MapsOn)) key&=~(TriOn|SpecAaOn);
  if (e->control&Generic) key|=(2*PomOn-1)|MotionOn;
  if (w->alpha) key|=AlphaOn;
  if (e->media) key|=MediaOn;
  if (w->mediums) key|=VolumeOn;
  if (w->med_tlas_nulls) key|=HullsOn;
  if (e->film) key|=FilmOn;
  if (e->mean_guides) key|=MeanOn;
  if (e->caught) key|=CatcherOn;
  if (e->groups) key|=LampsOn;
  if (e->matte) key|=MatteOn;
  if (w->spheres) key|=SpheresOn;
  if (pt_has_fog_air_ext(w)) key|=FogAirExtOn;
  if (w->holdout) key|=HoldoutOn;
  if (w->light_tree) key|=TreeOn;
  else if (pt_small_light_active(w)) key|=PickOn;
  if (w->dome && c[BS_CAM_HDRI_SOURCE]>0.f && c[BS_CAM_HDRI_SOURCE]!=floorf(c[BS_CAM_HDRI_SOURCE])) key|=EnvLinearOn;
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
static Kernels *compile(Compute *g,SharedCache *sc,uint64_t key,bool seed,bool bake,bool shafts) {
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
    const char *balls=key&SpheresOn ? spheres_wgsl : spheres_stub,*weave=key&MatExtOn ? mat_ext_wgsl : mat_ext_stub;
    const char *murk=key&VolumeOn ? volume : empty,*apart=key&LampsOn ? lamps : together;
    const char *media_hdr=key&MediaOn ? "const hasMedia=true;\n" : "const hasMedia=false;\n";
    const char *film_hdr=key&CatcherOn ? "const hasFilm=true;\nconst hasCatcher=true;\n" :
      key&FilmOn ? "const hasFilm=true;\nconst hasCatcher=false;\n" : "const hasFilm=false;\nconst hasCatcher=false;\n";
    const char *header=key&Paged ? pages : tables;
    // WGSL wants its enable directives before any declaration.
    const char *walk=key&QueryOn ? query :
      "fn hardware(r:Ray,mask:u32,start:f32,end:f32,cover:u32)->Hit {return Hit(end,vec2f(0),none,none);}\n";
    const char *hull=key&HullsOn ? hulls : bodiless;
    const char *const parts[]={thermal,balls,weave,murk,hull,apart,media_hdr,header,walk};
    size_t size=HeadBytes+sizeof kernels+sizeof rays;
    for (unsigned i=0;i<sizeof parts/sizeof parts[0];i++) size+=strlen(parts[i]);
    char *source=malloc(size);
    if (!source) return NULL;
    int n=snprintf(source,HeadBytes,"%s%sconst hasQuery=%s;\nconst hasMotion=%s;\nconst hasPrio=%s;\n"
                   "const hasAlpha=%s;\nconst hasTriplanar=%s;\nconst hasSpecAa=%s;\nconst hasMatte=%s;\nconst hasFogAirExt=%s;\n"
                   "const meanGuides=%s;\nconst hasHoldout=%s;\nconst hasEnvLinear=%s;\nconst hasPick=%s;\nconst hasTree=%s;\n",
                   key&QueryOn ? "enable wgpu_ray_query;\n" : "",film_hdr,key&QueryOn ? "true" : "false",
                   key&MotionOn ? "true" : "false",key&PrioOn ? "true" : "false",
                   key&AlphaOn ? "true" : "false",key&TriOn ? "true" : "false",key&SpecAaOn ? "true" : "false",
                   key&MatteOn ? "true" : "false",key&FogAirExtOn ? "true" : "false",
                   key&MeanOn ? "true" : "false",key&HoldoutOn ? "true" : "false",
                   key&EnvLinearOn ? "true" : "false",key&PickOn ? "true" : "false",key&TreeOn ? "true" : "false");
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
      fprintf(stderr,"trace: prepared variant=%llu, %u entry points in %.1f s\n",(unsigned long long)key,count,(now_ms()-start)*1e-3);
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
