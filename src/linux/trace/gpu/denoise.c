// Runs filter.c's à trous passes on the GPU that traced the plate. The CPU
// filter stays the reference and takes over whenever this one can't run.
#include "../../compute.h"
#include "../../rows.h"
#include "../transport.h"
#include "tile_policy.h"
#ifdef _WIN32
#include "../../../win/compat.h"
#else
#include <pthread.h>
#endif
#include <stdio.h>
#include <stdlib.h>

static const char shader[]={
#embed "denoise.wgsl.inc"
,0};
typedef struct {
  uint32_t width,rows;
  int32_t step;
  uint32_t last,history,wide;
  float coverage,budget,phi_n2,phi_z,cone,pupil,focus;
  uint32_t pad[51]; // uniform offsets are multiples of 256 bytes
} Pass;
typedef struct { float normal[3],z,tint[3],rough; } Surface32;
typedef struct { uint32_t id; float second; } Key;
static_assert(sizeof(Pass)==256 && sizeof(Surface32)==32 && sizeof(Key)==8);
enum { MaxPasses=6 };
// One per thread, beside its device: a 1080p plate holds about 400 MB, and
// a larger one no more, because it goes through in strips.
typedef struct {
  WGPUDevice device;
  WGPUComputePipeline pipe;
  Storage batch,surfaces,keys,light[2],up[3],read;
  bool off;
} Denoise;

static void clear(Denoise *d) {
  if (d->pipe) wgpuComputePipelineRelease(d->pipe);
  Storage *all[]={&d->batch,&d->surfaces,&d->keys,&d->light[0],&d->light[1],&d->up[0],&d->up[1],&d->up[2],&d->read};
  for (unsigned j=0;j<sizeof all/sizeof *all;j++)
    bs_release(all[j]);
  d->pipe=NULL;
  d->device=NULL;
}
static pthread_once_t once=PTHREAD_ONCE_INIT;
static pthread_key_t slot;
static bool slot_ok;
static void drop(void *ptr) {
  if (ptr) clear(ptr);
  free(ptr);
}
static void init_slot(void) { slot_ok=pthread_key_create(&slot,drop)==0; }
static Denoise *state(WGPUDevice device) {
  pthread_once(&once,init_slot);
  if (!slot_ok) return NULL;
  Denoise *d=pthread_getspecific(slot);
  if (!d) {
    d=calloc(1,sizeof *d);
    if (!d || pthread_setspecific(slot,d)!=0) { free(d); return NULL; }
  }
  if (d->device!=device) { clear(d); d->device=device; }
  return d;
}

// A run of rows on its way in or out. `top` is where its first row sits in the plate.
typedef struct {
  const Exposure *e;
  unsigned top;
  Surface32 *surfaces;
  Key *keys;
  V4 *light;
} Upload;
static void pack(void *ptr,unsigned y) {
  const Upload *u=ptr;
  const Exposure *e=u->e;
  size_t at=(size_t)(u->top+y)*e->width,to=(size_t)y*e->width;
  for (unsigned x=0;x<e->width;x++,at++,to++) {
    const Guide *g=e->guide+at;
    u->surfaces[to]=(Surface32){{g->normal.x,g->normal.y,g->normal.z},g->z,{g->tint.x,g->tint.y,g->tint.z},g->rough};
    u->keys[to]=(Key){g->id,g->second};
    u->light[2*to]=e->output[at];
    u->light[2*to+1]=e->glossy[at];
  }
}
typedef struct { size_t width; const V4 *in; V4 *out; } Download;
static void store(void *ptr,unsigned y) {
  const Download *d=ptr;
  memcpy(d->out+y*d->width,d->in+y*d->width,d->width*sizeof(V4));
}

// How far the passes read beyond a row, added up. With this many spare rows on
// each open side, a strip gives the same pixels as the whole plate at once.
static unsigned halo(unsigned passes) {
  unsigned wide=1u<<passes;
  return wide-2+(wide>3 ? wide : 3);
}
static void prepare(const Exposure *e,unsigned rows,unsigned passes,Pass *out) {
  const float *c=e->world->c;
  bool sweep=c[BS_CAM_CLOSE_TAN_HALF_FOV]>0,history=c[BS_CAM_HISTORY_COUNT]!=0,wide=e->control&Wide;
  float slope=sweep ? .5f*(c[BS_CAM_TAN_HALF_FOV]+c[BS_CAM_CLOSE_TAN_HALF_FOV]) : c[BS_CAM_TAN_HALF_FOV];
  float lens=sweep ? .5f*(c[BS_CAM_LENS_RADIUS]+c[BS_CAM_CLOSE_LENS_RADIUS]) : c[BS_CAM_LENS_RADIUS];
  float focus=sweep ? .5f*(1/c[BS_CAM_FOCUS]+1/c[BS_CAM_CLOSE_FOCUS]) : 1/c[BS_CAM_FOCUS];
  float budget=c[BS_CAM_OPAQUE_SPP] && c[BS_CAM_OPAQUE_SPP]<c[BS_CAM_SPP] ? c[BS_CAM_OPAQUE_SPP] : c[BS_CAM_SPP];
  for (unsigned j=0;j<passes;j++) {
    bool last=j+1==passes;
    float coverage=last && !history ? sat(c[BS_CAM_IN_COVERAGE_FILTER]) : 0;
    out[j]=(Pass){.width=e->width,.rows=rows,.step=1<<j,.last=last,.history=history,.wide=wide,
      .coverage=coverage,.budget=budget,.phi_n2=sq(c[BS_CAM_PHI_N]),.phi_z=c[BS_CAM_PHI_Z],.cone=2*slope/e->height,
      .pupil=coverage>0 && slope>0 && !wide ? lens*e->height/(2*slope) : 0,.focus=focus};
  }
}
static bool reserve(Compute *g,Denoise *d,size_t n) {
  WGPUBufferUsage in=WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst;
  return (d->pipe || (d->pipe=bs_wgsl(g,shader,"denoise"))!=NULL) &&
    bs_reserve(g,&d->batch,MaxPasses*sizeof(Pass),WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst) &&
    bs_reserve(g,&d->surfaces,n*sizeof(Surface32),in) && bs_reserve(g,&d->keys,n*sizeof(Key),in) &&
    bs_reserve(g,&d->light[0],2*n*sizeof(V4),in|WGPUBufferUsage_CopySrc) &&
    bs_reserve(g,&d->light[1],2*n*sizeof(V4),in|WGPUBufferUsage_CopySrc) &&
    bs_reserve(g,&d->read,n*sizeof(V4),WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
}
// Filter `rows` rows from `top` on, and keep those from y0 to y1.
static bool strip(Compute *g,Denoise *d,const Exposure *e,unsigned top,unsigned rows,unsigned passes,
                  unsigned y0,unsigned y1,V4 *out) {
  size_t n=(size_t)rows*e->width;
  const size_t bytes[3]={n*sizeof(Surface32),n*sizeof(Key),2*n*sizeof(V4)};
  void *maps[3]={0};
  bs_push(g);
  bool ok=true;
  for (unsigned j=0;ok && j<3;j++)
    ok=(maps[j]=bs_map_write(g,d->up+j,bytes[j]))!=NULL;
  if (ok) bs_rows(rows,pack,&(Upload){e,top,maps[0],maps[1],maps[2]});
  for (unsigned j=0;j<3;j++)
    if (maps[j]) bs_unmap(d->up[j]);
  Pass plan[MaxPasses];
  prepare(e,rows,passes,plan);
  if (ok) wgpuQueueWriteBuffer(g->queue,d->batch.handle,0,plan,passes*sizeof(Pass));
  WGPUCommandEncoder enc=ok ? wgpuDeviceCreateCommandEncoder(g->device,NULL) : NULL;
  const Storage to[3]={d->surfaces,d->keys,d->light[0]};
  ok=enc!=NULL;
  for (unsigned j=0;ok && j<3;j++)
    wgpuCommandEncoderCopyBufferToBuffer(enc,d->up[j].handle,0,to[j].handle,0,bytes[j]);
  for (unsigned j=0;ok && j<passes;j++) {
    Binding args[]={{{d->batch.handle,(j+1)*sizeof(Pass)},j*sizeof(Pass)},{d->surfaces,0},{d->keys,0},
                    {d->light[j%2],0},{d->light[1-j%2],0}};
    // A pass is one submission, so the OS GPU watchdog never waits for them all.
    ok=bs_dispatch(g,enc,d->pipe,args,5,(e->width+7)/8,(rows+7)/8,1) && (j+1==passes || bs_flush(g,&enc));
  }
  const V4 *in=ok ? bs_map(g,enc,d->light[passes%2],d->read,n*sizeof(V4)) : NULL;
  if (enc) wgpuCommandEncoderRelease(enc);
  // Nothing reaches the plate before the errors are in.
  if (!bs_pop(g) || !in) {
    if (in) bs_unmap(d->read);
    return false;
  }
  size_t w=e->width;
  bs_rows(y1-y0,store,&(Download){w,in+(y0-top)*w,out+y0*w});
  bs_unmap(d->read);
  return true;
}
static const char *denoise(Compute *g,Denoise *d,const Exposure *e,V4 *tmp) {
  unsigned passes=(unsigned)e->world->c[BS_CAM_DENOISE_PASSES],height=e->height;
  if (passes>MaxPasses) return "too many passes";
  // 64 MiB a binding is one 1080p plate, at 32 bytes a pixel in the widest.
  size_t most=(64u<<20)/sizeof(Surface32)/e->width;
  unsigned rows=most<height ? (unsigned)most : height,rim=halo(passes);
  if (rows<height && rows<=2*rim) return "plate too wide";
  // Later strips still read the rows above them, so they can't land in place.
  V4 *out=rows<height ? tmp : e->output;
  bool ok=reserve(g,d,(size_t)rows*e->width);
  unsigned strips=0;
  for (unsigned y=0;ok && y<height;) {
    unsigned top=y>rim ? y-rim : 0;
    if (top>height-rows) top=height-rows;
    unsigned end=top+rows<height ? top+rows-rim : height;
    ok=strip(g,d,e,top,rows,passes,y,end,out);
    y=end;
    strips++;
  }
  if (!ok) return "dispatch or readback failed";
  if (out!=e->output) memcpy(e->output,out,(size_t)e->width*height*sizeof(V4));
  if (getenv("BLOODSHOT_GPU_INFO"))
    fprintf(stderr,"trace: denoiser on the GPU, %u passes, %u strips\n",passes,strips);
  return NULL;
}
// An RTX 5090's driver reset on Windows during a test run of this filter (driver
// 617.24), and we don't know why. There it is on by default only for the cards that
// drew hundreds of frames with it without a reset. BLOODSHOT_GPU_DENOISE=1 turns it on.
static bool by_default(const char *adapter) {
#ifdef _WIN32
  static const char *const tested[]={"NVIDIA RTX A4000 (","NVIDIA RTX 6000 Ada Generation ("};
  for (unsigned j=0;j<sizeof tested/sizeof tested[0];j++)
    if (strstr(adapter,tested[j])) return true;
  return false;
#else
  (void)adapter;
  return true;
#endif
}
// False leaves the plate untouched for the CPU filter. BLOODSHOT_GPU_DENOISE=0
// always does, and so do software adapters and integrated GPUs, where a pass
// over a whole plate could take longer than the watchdog allows.
bool pt_filter_gpu(const Exposure *e,V4 *tmp) {
  const char *want=getenv("BLOODSHOT_GPU_DENOISE");
  if ((want && !strcmp(want,"0")) || !e->world->c[BS_CAM_DENOISE_PASSES]) return false;
  Compute *g=bs_compute();
  if (!want && !by_default(g->adapter)) return false;
  if (!g->device || g->software || pt_adapter_is_integrated(g->adapter)) return false;
  Denoise *d=state(g->device);
  if (!d || d->off) return false;
  const char *err=denoise(g,d,e,tmp);
  if (err) {
    fprintf(stderr,"trace: GPU denoiser off (%s%s%s)\n",err,g->error[0] ? ": " : "",g->error);
    clear(d);
    d->off=true;
    g->error[0]=0;
  }
  return !err;
}
