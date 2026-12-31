// Shader variants of the wgpu path tracer: their source, what a scene needs of it,
// and the per-thread cache of compiled entry points. Only dispatch.c includes this.
#pragma once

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

enum { MapsOn=1, GlossOn=2, GlassOn=4, DetailOn=8, CoatOn=16, AirOn=32, DiOn=64, GridOn=128,
       PaneOn=256, StarOn=512, PaintOn=1024, LocalOn=2048, SkinOn=4096, FiberOn=8192, FuzzOn=16384, PomOn=32768, Paged=65536,
           FireOn=131072, MediaOn=262144, QueryOn=524288, FilmOn=1048576, PrioOn=2097152, VolumeOn=4194304,
           MotionOn=8388608, CatcherOn=16777216,
       AlphaOn=1<<25, ClothOn=1<<26, SheerOn=1<<27, TriOn=1<<28, WeatherOn=1<<29, MeanOn=1<<30, Cache=12, HeadBytes=1024 };
// Bit 31 is LampsOn in lamps.h.
static const uint64_t HoldoutOn=1ull<<32,EnvLinearOn=1ull<<33,HullsOn=1ull<<34;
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
    bool painted=((w->objects[j].canopy ? w->objects[j].canopy : &w->bank->meshes[w->objects[j].mesh])->span.count&PaintBit)!=0u;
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
                         painted || (ext && ext->present_bits))) key|=GlossOn;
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
  if (w->med_tlas_nulls) key|=HullsOn;
  if (e->film) key|=FilmOn;
  if (e->mean_guides) key|=MeanOn;
  if (e->caught) key|=CatcherOn;
  if (e->groups) key|=LampsOn;
  if (w->holdout) key|=HoldoutOn;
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
    const char *yarns=key&ClothOn ? cloth : bare,*axes=key&TriOn ? triplanar : unwrapped,*air=key&WeatherOn ? weather : fresh;
    const char *murk=key&VolumeOn ? volume : empty,*apart=key&LampsOn ? lamps : together;
    const char *media_hdr=key&MediaOn ? "const hasMedia=true;\n" : "const hasMedia=false;\n";
    const char *film_hdr=key&CatcherOn ? "const hasFilm=true;\nconst hasCatcher=true;\n" :
      key&FilmOn ? "const hasFilm=true;\nconst hasCatcher=false;\n" : "const hasFilm=false;\nconst hasCatcher=false;\n";
    const char *header=key&Paged ? pages : tables;
    // WGSL wants its enable directives before any declaration.
    const char *walk=key&QueryOn ? query :
      "fn hardware(r:Ray,mask:u32,start:f32,end:f32,cover:u32)->Hit {return Hit(end,vec2f(0),none,none);}\n";
    const char *hull=key&HullsOn ? hulls : bodiless;
    const char *const parts[]={thermal,yarns,axes,air,murk,hull,apart,media_hdr,header,walk};
    size_t size=HeadBytes+sizeof kernels+sizeof rays;
    for (unsigned i=0;i<sizeof parts/sizeof parts[0];i++) size+=strlen(parts[i]);
    char *source=malloc(size);
    if (!source) return NULL;
    int n=snprintf(source,HeadBytes,"%s%sconst hasQuery=%s;\nconst hasMotion=%s;\nconst hasPrio=%s;\n"
                   "const hasAlpha=%s;\nconst hasSheer=%s;\nconst meanGuides=%s;\nconst hasHoldout=%s;\nconst hasEnvLinear=%s;\n",
                   key&QueryOn ? "enable wgpu_ray_query;\n" : "",film_hdr,key&QueryOn ? "true" : "false",
                   key&MotionOn ? "true" : "false",key&PrioOn ? "true" : "false",
                   key&AlphaOn ? "true" : "false",key&SheerOn ? "true" : "false",
                   key&MeanOn ? "true" : "false",key&HoldoutOn ? "true" : "false",
                   key&EnvLinearOn ? "true" : "false");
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
