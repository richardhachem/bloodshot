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
#include "dispatch_cache.h"

typedef struct {
  const Exposure *e;
  const Pixel *in;
  // Pixels in the strip, its first pixel in the image, then the eye media (and matte), catcher and light group planes.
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
    const Pixel *mp=s->in+s->media+j;
    if (e->media) e->media[at]=(PtMedia){mp->total.xyz,mp->normal_z.xyz,mp->tint_rough.xyz};
    if (e->matte) e->matte[at]=mp->worst.xyz;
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
// Inspect only validated strips already on the host. Walk lobes together so
// the first reported pixel is in frame order even for split exposures.
static bool report_nonfinite_strip(const Pixel *out,size_t size,unsigned width,unsigned y,bool split) {
  for (size_t j=0;j<size;j++) {
    for (unsigned plane=0;plane<(split ? 2u : 1u);plane++) {
      V4 v=out[plane*size+j].total;
      if (finite3(v.xyz) && isfinite(v.w)) continue;
      fprintf(stderr,"trace: non-finite wgpu raw %s x=%zu y=%zu r=%g g=%g b=%g w=%g samples=%u\n",
              plane ? "glossy" : (split ? "diffuse" : "total"),j%width,y+j/width,
              v.x,v.y,v.z,v.w,out[j].samples);
      return true;
    }
  }
  return false;
}
static const char *trace(Compute *g,TraceBuffers *b,uint64_t key,Exposure *e,const Layout *layout,const Moments *moments) {
  const float *c=e->world->c;
  unsigned passes=(unsigned)c[BS_CAM_PROBE_ITERS];
  SharedCache *sc=cache_get(g->device);
  Kernels *psos=sc ? compile(g,sc,key,c[BS_CAM_DI_CANDIDATES] && (e->world->light_count || e->world->dome),passes>0,
                             pt_has_shafts(e->world)) : NULL;
  if (!psos) return "cannot initialize wgpu tracer";
  // Bit 16 asks pixel.wgsl.inc to average primary guides across samples, matching
  // integrate.c's (e->guide && !e->budget) even at denoise_passes == 0 (PassReveal3D/AOVs).
  uint32_t mode_bits=e->control|((e->guide && !e->budget) ? 0x10000u : 0u);
  Batch packet={.width=e->width,.height=e->height,.mode=mode_bits,.panes=e->world->panes};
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
  if (err) return err;
  // Keep Pixel at 96 bytes: store the optional glossy lobe plane right after
  // the diffuse strip, and the optional plane of the eye media and the mattes after that.
  bool split=c[BS_CAM_DENOISE_PASSES]!=0;
  bool media=e->media || e->matte;
  size_t media_plane=split ? 2 : 1;
  size_t caught_plane=media_plane+(media ? 1 : 0);
  size_t lamp_plane=caught_plane+(e->caught ? 1 : 0);
  size_t planes=lamp_plane+(e->groups ? LampPlanes : 0);
  bool info=getenv("BLOODSHOT_GPU_INFO")!=NULL;
  bool inspect_raw=info;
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
    if (inspect_raw && bad>=size && report_nonfinite_strip(in,size,e->width,y,split)) inspect_raw=false;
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
  if (!err && e->matte) e->has_matte=true;
  if (!err && info) {
    size_t table=b->nodes.capacity+b->indices.capacity+b->vertices.capacity+b->atlas.capacity;
    size_t allocated=sc->tables.size+b->batch.size+b->objects.size+b->result.size+b->read.size+b->aux.size;
    const Volume *v=&b->volume;
    size_t volume=8ull*v->width*v->height*v->depth;
    fprintf(stderr,"trace: wgpu %ux%u, %u spp, %u strips, %u batches (rows %u..%u, spp %u..%u, peak %.1f ms), "
            "variant=%llu, DI=%u grids=%u, buffers=%zu B, pages=%zu B, volume=%zu B, "
            "geometry write=%zu B, atlas write=%zu B, moments=%u, rays=%s\n",
            e->width,e->height,count,strips,batches,seen_min_rows,seen_max_rows,seen_min_spp,seen_max_spp,peak_ms,
            (unsigned long long)key,packet.di_fields,passes,allocated+(layout->paged ? 0 : table),layout->paged ? table : 0,volume,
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
  e->denoised=false;
  e->denoised_out=NULL;
  if (mode && !strcmp(mode,"cpu")) return NULL;
  bool force=mode && !strcmp(mode,"wgpu");
  bool vulkan=mode && !strcmp(mode,"vulkan");
  if (mode && !force && !vulkan && strcmp(mode,"auto")) return "BLOODSHOT_TRACE must be auto, vulkan, cpu or wgpu";
  // With ray tracing hardware, wgpu is the faster of the two and traces more scenes, so
  // auto then takes it first. Without, only Vulkan reaches the hardware.
  Compute *g=vulkan ? NULL : bs_compute();
  bool first=g && g->device && !g->software && g->queries;
  if (!force && !first) {
    const char *failure=pt_vulkan(s,e,vulkan);
    if (!failure) { *active=true; return NULL; }
    if (getenv("BLOODSHOT_GPU_INFO")) fprintf(stderr,"trace: vulkan unavailable: %s\n",failure);
    if (vulkan) return failure;
  }
  const char *err=pt_layout(e,0,false,NULL);
  if (err && !force && first && !pt_vulkan(s,e,false)) { *active=true; return NULL; }
  if (err) return refuse(err,force);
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
  uint64_t key=capability(e);
#ifndef _WIN32
  bs_compute_on_release(dispatch_release_tls);
#endif
  if (!s->device) {
    s->device=calloc(1,sizeof(TraceBuffers));
    if (!s->device) return "cannot allocate wgpu path state";
#ifndef _WIN32
    BufNode *node=malloc(sizeof *node);
    if (node) { *node=(BufNode){.scene=s,.buf=s->device,.next=tls_bufs}; tls_bufs=node; }
#endif
  }
  Layout wide;
  Moments moments;
  pt_moments(e,&moments);
  if (g->queries && !pt_layout(e,g->storage,true,&wide)) {
    uint64_t hard=key|(wide.paged ? Paged : 0)|(pt_split(e->world,moments.tile>0) ? QueryOn : 0);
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
  if (err && !force) { note_cpu_fallback(err,g->error); return NULL; }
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
  uint64_t key=capability(e)|(layout.paged ? Paged : 0)|(wide && pt_split(e->world,false) ? QueryOn : 0);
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
  if (err) return err;
  const Binding args[]={{b->batch,0},{b->objects,0},{b->nodes.buffer,0},{b->indices.buffer,0},{b->vertices.buffer,0},
                        {b->atlas.buffer,0},{0}};
  memcpy(out->args,args,sizeof args);
  out->args[8]=(Binding){b->aux,0};
  // An automatic layout has only what the shader reads: no sampling tables
  // here, and nothing in aux but the media.
  out->mask=0x1ff&~(1u<<6)&~(key&VolumeOn ? 0 : 1u<<8);
  if (layout.paged) out->mask&=~bind_pages(b,&out->extra);
  return NULL;
}
