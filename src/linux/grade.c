// Records the film grade as one command buffer: decode, glow, aperture, then the full-resolution
// pass. Radii, weights and thresholds are worked out here exactly as the CPU reference does.
#include "grade.h"
#include "../gpu/color_transfer_abi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The preprocessor writes the shader's constants, so they can't drift from the shared headers.
#define TEXT_(...) #__VA_ARGS__
#define TEXT(...) TEXT_(__VA_ARGS__) "\n"
static const char constants[]=
TEXT(const AGX_INSET=mat3x3f(BS_AGX_INSET_C0_R,BS_AGX_INSET_C0_G,BS_AGX_INSET_C0_B,
  BS_AGX_INSET_C1_R,BS_AGX_INSET_C1_G,BS_AGX_INSET_C1_B,BS_AGX_INSET_C2_R,BS_AGX_INSET_C2_G,BS_AGX_INSET_C2_B);
const AGX_OUTSET=mat3x3f(BS_AGX_OUTSET_C0_R,BS_AGX_OUTSET_C0_G,BS_AGX_OUTSET_C0_B,
  BS_AGX_OUTSET_C1_R,BS_AGX_OUTSET_C1_G,BS_AGX_OUTSET_C1_B,BS_AGX_OUTSET_C2_R,BS_AGX_OUTSET_C2_G,BS_AGX_OUTSET_C2_B);
const AGX_FLOOR=BS_AGX_LOG2_FLOOR; const AGX_OFFSET=BS_AGX_LOG2_OFFSET; const AGX_RANGE=BS_AGX_LOG2_RANGE;
const AGX_PIVOT=BS_AGX_LOG2_PIVOT_NUM/BS_AGX_LOG2_RANGE; const AGX_GAMMA=BS_AGX_GAMMA;
const AGX_C6=BS_AGX_POLY_C6; const AGX_C5=BS_AGX_POLY_C5; const AGX_C4=BS_AGX_POLY_C4; const AGX_C3=BS_AGX_POLY_C3;
const AGX_C2=BS_AGX_POLY_C2; const AGX_C1=BS_AGX_POLY_C1; const AGX_C0=BS_AGX_POLY_C0;)
TEXT(const OCIO_INSET=mat3x3f(BS_AGX_OCIO_INSET_C0_R,BS_AGX_OCIO_INSET_C0_G,BS_AGX_OCIO_INSET_C0_B,
  BS_AGX_OCIO_INSET_C1_R,BS_AGX_OCIO_INSET_C1_G,BS_AGX_OCIO_INSET_C1_B,
  BS_AGX_OCIO_INSET_C2_R,BS_AGX_OCIO_INSET_C2_G,BS_AGX_OCIO_INSET_C2_B);
const OCIO_OUTSET=mat3x3f(BS_AGX_OCIO_OUTSET_C0_R,BS_AGX_OCIO_OUTSET_C0_G,BS_AGX_OCIO_OUTSET_C0_B,
  BS_AGX_OCIO_OUTSET_C1_R,BS_AGX_OCIO_OUTSET_C1_G,BS_AGX_OCIO_OUTSET_C1_B,
  BS_AGX_OCIO_OUTSET_C2_R,BS_AGX_OCIO_OUTSET_C2_G,BS_AGX_OCIO_OUTSET_C2_B);
const OCIO_FLOOR=BS_AGX_OCIO_LOG2_FLOOR; const OCIO_OFFSET=BS_AGX_OCIO_LOG2_OFFSET;
const OCIO_CLAMP=BS_AGX_OCIO_LOG2_CLAMP; const OCIO_GAMMA=BS_AGX_OCIO_GAMMA;
const OCIO_XP=BS_AGX_OCIO_CURVE_XP; const OCIO_YP=BS_AGX_OCIO_CURVE_YP; const OCIO_SLOPE=BS_AGX_OCIO_CURVE_SLOPE;
const OCIO_LO=BS_AGX_OCIO_CURVE_SLOPE_LO; const OCIO_HI=BS_AGX_OCIO_CURVE_SLOPE_HI;
const OCIO_KEEP=BS_AGX_OCIO_HUE_KEEP; const OCIO_GUARD=BS_AGX_OCIO_GUARD_POWER;
const OCIO_LUM=vec3f(BS_AGX_OCIO_LUM_R,BS_AGX_OCIO_LUM_G,BS_AGX_OCIO_LUM_B);
const GRAIN_SIZE_MAX=BS_CINEMA_GRAIN_SIZE_MAX;);
static const char shader[]={
#embed "shutter.wgsl.inc"
,
#embed "display.wgsl.inc"
,
#embed "grade.wgsl.inc"
,0};

// Entry points, and the bindings that each one uses.
typedef enum { Decode, Gather, Blur, Extract, Reduce, Expand, Energy, Scatter, Blades, Develop, Finish8, FinishLinear, StageCount } Stage;
static const struct { const char *entry; unsigned mask; } stages[StageCount]={
  [Decode]={"decode",0x25}, [Gather]={"gather",0x13}, [Blur]={"blur",0x51},
  [Extract]={"extract",0x13}, [Reduce]={"reduce",0x11}, [Expand]={"expand",0x11},
  [Energy]={"energy",0x13}, [Scatter]={"scatter",0x11}, [Blades]={"blades",0x11},
  [Develop]={"develop",0x33}, [Finish8]={"finish8",0x1f}, [FinishLinear]={"finish_linear",0x3b},
};
typedef struct { uint32_t at,w,h,pad; } Area;
typedef struct {
  float slots[48];
  uint32_t w,h,plate,split;
  float knee[4],look[4],lens[4],soft[4],dye[4],flare[4];
  Area core,tail,stop;
  float aim[4],burst[4];
  Area src,dst;
  float a[4];
  uint32_t pad[20]; // uniform offsets are multiples of 256 bytes
} Look;
static_assert(sizeof(Look)==512);
enum { MaxPasses=32, KernelSize=376 };
struct Grade {
  WGPUShaderModule module;
  WGPUComputePipeline pipes[StageCount];
  Storage film,light,sheet,kernel,batch,read;
  bool off;
  // The frame being recorded.
  Look look,passes[MaxPasses];
  Stage order[MaxPasses];
  unsigned count,used;
  float weights[2*KernelSize];
};

void bs_grade_close(Grade **slot) {
  Grade *s=*slot;
  if (!s) return;
  for (int j=0;j<StageCount;j++)
    if (s->pipes[j]) wgpuComputePipelineRelease(s->pipes[j]);
  Storage *all[]={&s->film,&s->light,&s->sheet,&s->kernel,&s->batch,&s->read};
  for (unsigned j=0;j<sizeof all/sizeof *all;j++)
    bs_release(all[j]);
  if (s->module) wgpuShaderModuleRelease(s->module);
  free(s);
  *slot=NULL;
}
extern bool bs_consume_fault(void);
static Grade *open_grade(Grade **slot) {
  Grade *s=*slot;
  if (!s) {
    s=*slot=calloc(1,sizeof *s);
    if (!s) return NULL;
    // The UI doesn't name its adapter. Both devices take the first hardware adapter if there is one.
    const Compute *probe=bs_compute();
    const char *want=getenv("BLOODSHOT_GPU_GRADE");
    const char *why=want && !strcmp(want,"0") ? "BLOODSHOT_GPU_GRADE=0" : !probe->device ? "no compute device" :
        probe->software && !(want && !strcmp(want,"1")) ? "software adapter" : NULL;
    s->off=why!=NULL;
    if (getenv("BLOODSHOT_GPU_INFO"))
      fprintf(stderr,"grade: on the %s%s%s%s\n",why ? "CPU" : "GPU",why ? " (" : "",why ? why : "",why ? ")" : "");
  }
  return s->off || bs_consume_fault() ? NULL : s;
}
static WGPUComputePipeline pipeline(Compute *gpu,Grade *s,Stage stage) {
  if (s->pipes[stage]) return s->pipes[stage];
  if (!s->module) {
    size_t head=sizeof constants-1;
    char *text=malloc(head+sizeof shader);
    if (!text) return NULL;
    memcpy(text,constants,head);
    memcpy(text+head,shader,sizeof shader);
    WGPUShaderSourceWGSL wgsl=WGPU_SHADER_SOURCE_WGSL_INIT;
    wgsl.code=(WGPUStringView){text,head+sizeof shader-1};
    WGPUShaderModuleDescriptor md=WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain=&wgsl.chain;
    s->module=wgpuDeviceCreateShaderModule(gpu->device,&md);
    free(text);
    if (!s->module) return NULL;
  }
  WGPUComputePipelineDescriptor pd=WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
  pd.compute.module=s->module;
  pd.compute.entryPoint=(WGPUStringView){stages[stage].entry,strlen(stages[stage].entry)};
  return s->pipes[stage]=wgpuDeviceCreateComputePipeline(gpu->device,&pd);
}

static Area area(Grade *s,unsigned w,unsigned h) {
  Area r={s->used,w,h,0};
  s->used+=w*h;
  return r;
}
static void add(Grade *s,Stage stage,Area src,Area dst,float a,float b,float c,float d) {
  if (s->count>=MaxPasses) return; // record() refuses the overflow
  Look *p=&s->passes[s->count];
  *p=s->look;
  p->src=src;
  p->dst=dst;
  p->a[0]=a; p->a[1]=b; p->a[2]=c; p->a[3]=d;
  s->order[s->count++]=stage;
}

// blur() in layer_blur.h for the canvas, gaussian() in negative.c for a plate.
static unsigned weights(Grade *s,unsigned at,float sigma,bool plate) {
  float *k=s->weights+at,total=0;
  if (!plate) sigma=lo(sigma,125.f);
  int r=(int)ceilf(lo(plate ? 333.f : 375.f,3.f*sigma));
  for (int j=0;j<=r;j++) {
    k[j]=expf(-.5f*sq(j/sigma)); total+=k[j]*(j ? 2 : 1);
  }
  for (int j=0;j<=r;j++)
    k[j]/=total;
  return (unsigned)r;
}
static void add_glow(Grade *s,const float *g,bool plate) {
  Look *l=&s->look;
  float th=g[BS_CINEMA_THRESHOLD];
  bool hdr=plate && th>1;
  if (!hdr) th=srgb_decode(sat(th));
  l->knee[1]=hi(.0001f,th*(hdr ? .08f : .5f));
  l->knee[0]=hdr ? th+l->knee[1] : th;
  l->knee[2]=l->knee[0]; l->knee[3]=l->knee[1];
  l->split=g[BS_CINEMA_HAL_THRESHOLD]>0.f;
  if (l->split) bs_halation_knee(g[BS_CINEMA_HAL_THRESHOLD],plate,&l->knee[2],&l->knee[3]);
  float hs=sat(g[BS_CINEMA_HAL_SPREAD]);
  if (g[BS_CINEMA_PYRAMID]<1) {
    unsigned w=(l->w+3)/4,h=(l->h+3)/4;
    Area core=area(s,w,h),tail=area(s,w,h),tmp=area(s,w,h);
    float sigma=bound(g[BS_CINEMA_SIGMA]*.25f,.8f,64.f);
    unsigned r=weights(s,0,sigma,plate);
    add(s,Gather,core,core,0,0,0,0);
    add(s,Blur,core,tmp,r,0,1,0);
    add(s,Blur,tmp,core,r,0,0,1);
    r=weights(s,KernelSize,hs>0.f ? lo(sigma*1.7320508f*(1.f+hs),128.f) : sigma*1.7320508f,plate);
    add(s,Blur,core,tmp,r,KernelSize,1,0);
    add(s,Blur,tmp,tail,r,KernelSize,0,1);
    l->core=core;
    l->tail=tail;
    return;
  }
  // The levels and weights of bs_bloom.
  float rgb_depth=bound(log2f(hi(2.f,g[BS_CINEMA_SIGMA])),1.f,6.f);
  float hal_depth=hs>0.f ? bound(log2f(hi(2.f,g[BS_CINEMA_SIGMA]*(1.f+3.f*hs))),1.f,6.f) : rgb_depth;
  Area level[7]={area(s,(l->w+1)/2,(l->h+1)/2)};
  int top=0;
  add(s,Extract,level[0],level[0],0,0,0,0);
  while (top<hi(rgb_depth,hal_depth) && (level[top].w>1 || level[top].h>1)) {
    level[top+1]=area(s,(level[top].w+1)/2,(level[top].h+1)/2);
    add(s,Reduce,level[top],level[top+1],0,0,0,0);
    top++;
  }
  for (int i=top;i-->0;) {
    float rw=sat(rgb_depth-i),hw=hs>0.f ? sat(hal_depth-i) : rw;
    add(s,Expand,level[i+1],level[i],rw*.71f,hw*(hs>0.f ? .94f+.035f*hs : .94f),bound(g[BS_CINEMA_PYRAMID]-1.f,0.f,6.f),0);
  }
  l->core=level[0];
}
// The passes of bs_stop, after its meter.
static bool add_stop(Grade *s,Raster p,const float *g,bool stellar) {
  Look *l=&s->look;
  Stop stop;
  if (!bs_meter(&stop,p,g,stellar,NULL)) return false;
  if (!stop.lit) return true;
  memcpy(l->aim,(float[]){stop.centre.x,stop.centre.y,stop.rms,stop.flux},sizeof l->aim);
  memcpy(l->burst,(float[]){stop.core,stop.bundle,stop.scale,stellar},sizeof l->burst);
  unsigned w=(p.w+1)/2,h=(p.h+1)/2;
  Area at=area(s,w,h),spare=area(s,w,h);
  add(s,Energy,at,at,0,0,0,0);
  float radius=bs_stop_radius(h),stretch=bound(g[BS_CINEMA_PYRAMID]-1.f,0.f,6.f);
  for (float d=stellar ? radius*.4f : 0;d>.5f;d*=.5f) {
    add(s,Scatter,at,spare,d,0,0,0);
    Area t=at; at=spare; spare=t;
  }
  for (float d=1;d<4*radius;d*=3) {
    add(s,Blades,at,spare,d,expf(-d/radius),expf(-d/(radius*(2+stretch))),0);
    Area t=at; at=spare; spare=t;
  }
  l->stop=at;
  return true;
}
static void begin(Grade *s,const float *g,unsigned w,unsigned h,bool plate) {
  s->count=s->used=0;
  Look *l=&s->look;
  *l=(Look){.w=w,.h=h,.plate=plate};
  memcpy(l->slots,g,BS_CINEMA_SLOTS*sizeof *g);
  l->look[0]=1.f/sqrtf(1.f-bound(g[BS_CINEMA_VIGNETTE],0.f,BS_CINEMA_VIGNETTE_MAX))-1.f;
  l->look[2]=plate ? lo(BS_CINEMA_CA_DEVICE_MAX,g[BS_CINEMA_CA]) : g[BS_CINEMA_CA];
  l->look[3]=hi(BS_CINEMA_AMB_RADIUS_MIN,plate ? lo(BS_CINEMA_AMB_RADIUS_MAX,g[BS_CINEMA_AMB_RADIUS]) : g[BS_CINEMA_AMB_RADIUS]);
  l->lens[3]=1.f;
}
static bool record(Compute *gpu,Grade *s,WGPUCommandEncoder enc,Storage input,Storage film,Storage params,Storage target) {
  if (!enc || s->count>=MaxPasses ||
      !bs_reserve(gpu,&s->light,16ull*(s->used ? s->used : 1),WGPUBufferUsage_Storage) ||
      !bs_reserve(gpu,&s->batch,sizeof s->passes,WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst) ||
      !bs_upload(gpu,&s->kernel,s->weights,sizeof s->weights)) return false;
  wgpuQueueWriteBuffer(gpu->queue,s->batch.handle,0,s->passes,s->count*sizeof *s->passes);
  for (unsigned j=0;j<s->count;j++) {
    const Look *p=&s->passes[j];
    Stage stage=s->order[j];
    bool first=stage==Decode;
    const Binding args[]={{s->batch,j*sizeof *p},{film,0},{first ? input : target,0},{params,0},
                          {s->light,0},{first ? film : target,0},{s->kernel,0}};
    WGPUComputePipeline pipe=pipeline(gpu,s,stage);
    if (!pipe || !bs_dispatch_mask(gpu,enc,pipe,args,stages[stage].mask,(p->dst.w+7)/8,(p->dst.h+7)/8,1)) return false;
  }
  return true;
}
// One failure sends the rest of this canvas's frames to the CPU.
static bool close_encoder(Compute *gpu,Grade *s,WGPUCommandEncoder enc,bool ok) {
  ok=bs_pop(gpu) && ok;
  if (enc) wgpuCommandEncoderRelease(enc);
  wgpuQueueRelease(gpu->queue);
  if (!ok) {
    fprintf(stderr,"grade: on the CPU (%s)\n",gpu->error[0] ? gpu->error : "GPU pass failed");
    s->off=true;
  }
  return ok;
}
static bool glows(const float *g) { return g[BS_CINEMA_BLOOM]>0 || g[BS_CINEMA_HALATION]>0; }
static Storage borrow(WGPUBuffer b) { return (Storage){b,wgpuBufferGetSize(b)}; }

bool bs_grade_sheet(const GradeSheet *from,void *out) {
  Grade *s=open_grade(from->state);
  if (!s) return false;
  const float *g=from->grade;
  Compute gpu={.instance=from->instance,.device=from->device,.queue=wgpuDeviceGetQueue(from->device)};
  const Area full={0,from->w,from->h,0};
  begin(s,g,from->w,from->h,false);
  if (from->stride) add(s,Decode,(Area){0,from->stride,from->h,0},full,0,0,0,0);
  if (glows(g)) add_glow(s,g,false);
  add(s,from->stride ? Finish8 : FinishLinear,full,full,0,0,0,0);
  size_t n=(size_t)from->w*from->h,bytes=(from->stride ? 4 : 16)*n;
  Storage input=borrow(from->pixels);
  bs_push(&gpu);
  WGPUCommandEncoder enc=wgpuDeviceCreateCommandEncoder(gpu.device,NULL);
  bool ok=enc && (!from->stride || bs_reserve(&gpu,&s->film,16*n,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst)) &&
      bs_reserve(&gpu,&s->sheet,bytes,WGPUBufferUsage_Storage|WGPUBufferUsage_CopySrc) &&
      bs_reserve(&gpu,&s->read,bytes,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst) &&
      record(&gpu,s,enc,input,from->stride ? s->film : input,borrow(from->params),s->sheet) &&
      bs_read(&gpu,enc,s->sheet,s->read,out,bytes);
  return close_encoder(&gpu,s,enc,ok);
}

bool bs_grade_plate(const GradePlate *to,Raster film,bool stellar,const float *g,uint32_t seed) {
  Grade *s=open_grade(to->state);
  if (!s) return false;
  Compute gpu={.instance=to->instance,.device=to->device,.queue=wgpuDeviceGetQueue(to->device)};
  begin(s,g,film.w,film.h,true);
  Look *l=&s->look;
  float weave=seed ? bound(g[BS_CINEMA_GATE_WEAVE],0.f,BS_CINEMA_GATE_WEAVE_MAX)*film.w/1920.f : 0.f;
  float flicker=seed ? bound(g[BS_CINEMA_FLICKER],0.f,BS_CINEMA_FLICKER_MAX) : 0.f;
  l->look[1]=g[BS_CINEMA_CONTRAST]>0 ? bound(g[BS_CINEMA_CONTRAST],BS_CINEMA_CONTRAST_MIN,BS_CINEMA_CONTRAST_MAX) : 1.f;
  l->lens[0]=bound(g[BS_CINEMA_DISTORT_K1],-BS_CINEMA_DISTORT_K1_MAX,BS_CINEMA_DISTORT_K1_MAX);
  l->lens[1]=weave*bs_seed_tri(seed,0xA511E9B3u,0x63D83595u);
  l->lens[2]=weave*bs_seed_tri(seed,0xD1B54A35u,0x94D049BBu);
  l->lens[3]=hi(1.f+bs_seed_tri(seed,0x3C6EF372u,0xBB67AE85u)*flicker,.5f);
  l->soft[0]=sat(g[BS_CINEMA_DIFFUSION]);
  l->soft[1]=bound(g[BS_CINEMA_MTF_SOFT],0.f,BS_CINEMA_MTF_SOFT_MAX);
  l->soft[2]=bound(g[BS_CINEMA_CORNER_SOFT],0.f,BS_CINEMA_CORNER_SOFT_MAX);
  l->soft[3]=sat(g[BS_CINEMA_STOCK]);
  l->dye[0]=bound(g[BS_CINEMA_SUB_SAT],0.f,BS_CINEMA_SUB_SAT_MAX);
  l->dye[1]=bound(g[BS_CINEMA_PRINT_WARMTH],-1.f,1.f);
  l->dye[2]=srgb_decode(bound(g[BS_CINEMA_TOE_LIFT],0.f,BS_CINEMA_TOE_LIFT_MAX));
  l->dye[3]=bound(g[BS_CINEMA_TOE_WARMTH],-1.f,1.f);
  l->flare[0]=sat(g[BS_CINEMA_HAL_SPREAD]);
  l->flare[1]=bs_star(g);
  l->flare[2]=sat(g[BS_CINEMA_VEIL]);
  l->flare[3]=sat(g[BS_CINEMA_COATING]);
  if (glows(g)) add_glow(s,g,true);
  const Area full={0,film.w,film.h,0};
  size_t n=(size_t)film.w*film.h;
  bs_push(&gpu);
  WGPUCommandEncoder enc=wgpuDeviceCreateCommandEncoder(gpu.device,NULL);
  bool ok=enc && (!bs_has_stop(g) || add_stop(s,film,g,stellar));
  add(s,Develop,full,full,0,0,0,0);
  ok=ok && bs_upload(&gpu,&s->film,film.px,16*n) &&
      record(&gpu,s,enc,(Storage){0},s->film,(Storage){0},borrow(to->plate));
  WGPUCommandBuffer cb=ok ? wgpuCommandEncoderFinish(enc,NULL) : NULL;
  if (cb) {
    wgpuQueueSubmit(gpu.queue,1,&cb);
    wgpuCommandBufferRelease(cb);
  }
  return close_encoder(&gpu,s,enc,cb!=NULL);
}
