// Runs shafts.c on the GPU that traces the scene. The CPU pass stays the
// reference and takes over whenever this one can't run.
#include "packet.h"
#include "tile_policy.h"
#include "../air.h"
#include "../../rows.h"
#include "../../stages.h"
#include <stdio.h>

enum { Depth, March, Upsample, Fill, Passes };
typedef struct { const Exposure *e; const V4 *in; } Plate;
static void add(void *ptr,unsigned y) {
  const Plate *p=ptr;
  const Exposure *e=p->e;
  float exposure=e->world->c[BS_CAM_EXPOSURE];
  for (size_t j=(size_t)y*e->width,end=j+e->width;j<end;j++) {
    V sum=p->in[j].xyz*exposure;
    e->output[j].xyz+=sum;
    if (e->media) e->media[j].volume+=sum;
  }
}
// One pass over its rows, and over the steps along each ray, in submissions
// that the pacer keeps well under the OS GPU watchdog.
static bool run(Compute *g,WGPUCommandEncoder *enc,const Bound *b,Batch *packet,unsigned pass,
                unsigned width,unsigned height,unsigned steps,unsigned *batches) {
  PtBatchPacer pacer;
  unsigned rows=0,group=0;
  pt_tile_budget(width,height,pt_adapter_is_integrated(g->adapter),&rows,&group);
  pt_pacer_init(&pacer,width,rows,steps,g->software);
  packet->iteration=pass;
  for (unsigned y=0;y<height;) {
    packet->origin=y;
    packet->rows=pt_pacer_begin_strip(&pacer,height-y);
    for (unsigned first=0;first<steps;) {
      unsigned step=pt_pacer_next_spp(&pacer,steps-first);
      packet->first=first;
      packet->end=first+step;
      wgpuQueueWriteBuffer(g->queue,b->args[0].storage.handle,0,packet,sizeof *packet);
      double start=bs_clock_ms();
      if (!bs_dispatch_inputs(g,*enc,b->pipe,b->args,b->mask,&b->extra,(width+7)/8,(packet->rows+7)/8,1) ||
          !bs_flush(g,enc)) return false;
      pt_pacer_record(&pacer,packet->rows,step,bs_clock_ms()-start);
      ++*batches;
      first=packet->end;
    }
    y+=packet->rows;
  }
  return true;
}
static const char *shafts(Compute *g,Scene *s,Exposure *e) {
  Bound b;
  const char *err=pt_bind_shafts(g,s,e,&b);
  if (err) return err;
  unsigned w=e->width,h=e->height,batches=0;
  size_t n=(size_t)w*h*sizeof(V4),half=(size_t)((w+1)/2)*((h+1)/2)*sizeof(V4);
  // The tracer is done with its pixels, and they are usually the larger.
  TraceBuffers *t=s->device;
  if (!bs_reserve(g,&t->result,n+half,WGPUBufferUsage_Storage|WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst) ||
      !bs_reserve(g,&t->read,n,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst)) return "no memory for the plate";
  b.args[7]=(Binding){t->result,0};
  unsigned steps=(unsigned)e->world->c[BS_CAM_AIR_STEPS]*e->world->light_count;
  bs_push(g);
  WGPUCommandEncoder enc=wgpuDeviceCreateCommandEncoder(g->device,NULL);
  // The last pass finds something only behind the bilateral upsample.
  unsigned passes=e->world->c[BS_CAM_AIR_BILATERAL] ? Passes : Fill;
  bool ok=enc!=NULL;
  for (unsigned j=0;ok && j<passes;j++) {
    bool coarse=j==March;
    ok=run(g,&enc,&b,&b.packet,j,coarse ? (w+1)/2 : w,coarse ? (h+1)/2 : h,j==March || j==Fill ? steps : 1,&batches);
  }
  const V4 *in=ok ? bs_map(g,enc,t->result,t->read,n) : NULL;
  if (enc) wgpuCommandEncoderRelease(enc);
  // Nothing reaches the plate before the errors are in.
  if (!bs_pop(g) || !in) {
    if (in) bs_unmap(t->read);
    return "dispatch or readback failed";
  }
  bs_rows(h,add,&(Plate){e,in});
  bs_unmap(t->read);
  if (getenv("BLOODSHOT_GPU_INFO"))
    fprintf(stderr,"trace: light shafts on the GPU, %u steps, %u batches\n",steps,batches);
  return NULL;
}
// False leaves the plate untouched for the CPU. A plate that the CPU traced
// stays there; one merged from its history has no single origin, so try.
bool pt_shafts_gpu(Scene *s,Exposure *e) {
  static _Thread_local WGPUDevice failed;
  const char *mode=getenv("BLOODSHOT_TRACE");
  if ((mode && !strcmp(mode,"cpu")) || e->cropped || !s->device ||
      !(e->on_gpu || e->world->c[BS_CAM_HISTORY_COUNT])) return false;
  Compute *g=bs_compute();
  if (!g->device || g->device==failed || (g->software && !(mode && !strcmp(mode,"wgpu")))) return false;
  const char *err=shafts(g,s,e);
  if (err) {
    fprintf(stderr,"trace: light shafts on the CPU (%s%s%s)\n",err,g->error[0] ? ": " : "",g->error);
    failed=g->device;
    g->error[0]=0;
  }
  return !err;
}
