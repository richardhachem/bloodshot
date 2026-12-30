// Linux uses one offscreen Vulkan device. Windows borrows the canvas queue.
// Validation errors, including shader translation failures, go back to the
// requesting author. Do not continue with an invalid wgpu object.
#include "compute.h"
#include "gpu_cards.h"
#include "rows.h"
#include "shader_cache.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "compute_instance.h"

static_assert(BS_STORAGE_LIMIT==BS_COMPUTE_BASE_STORAGE_BYTES &&
              BS_STORAGE_MAX==BS_COMPUTE_MAX_STORAGE_BYTES);

typedef struct {
  Compute *gpu;
  WGPUAdapter adapter;
  atomic_bool done;
  bool ok,poll;
} Wait;

static size_t view_len(WGPUStringView msg) {
  return msg.data ? (msg.length==WGPU_STRLEN ? strlen(msg.data) : msg.length) : 0;
}
static void explain(Compute *g,WGPUStringView msg,const char *reason) {
  if (g->error[0]) return;
  size_t len=view_len(msg);
  if (len>=sizeof g->error) len=sizeof g->error-1;
  snprintf(g->error,sizeof g->error,"%s%.*s",reason,(int)len,msg.data ? msg.data : "");
}
static void finish(Wait *w,bool ok,WGPUStringView msg,const char *reason) {
  w->ok=ok;
  if (!ok) explain(w->gpu,msg,reason);
  atomic_store_explicit(&w->done,true,memory_order_release);
}
static bool is_lost(Compute *gpu);
static bool wait(Wait *w) {
  while (!atomic_load_explicit(&w->done,memory_order_acquire)) {
    if (w->poll) wgpuDevicePoll(w->gpu->device,true,NULL);
    if (w->gpu->instance) wgpuInstanceProcessEvents(w->gpu->instance);
  }
  return w->ok && !is_lost(w->gpu);
}
static uint64_t lift(uint64_t base,uint64_t have,uint64_t most) {
  return have<=base ? base : have<most ? have : most;
}
// A Scene3D table past 8192 rows needs a taller texture page.
static void raise_pages(WGPUAdapter adapter,WGPULimits *want) {
  WGPULimits have=WGPU_LIMITS_INIT;
  if (wgpuAdapterGetLimits(adapter,&have)!=WGPUStatus_Success) return;
  uint32_t rows=bs_clamp_max_texture_2d(have.maxTextureDimension2D);
  if (rows>BS_COMPUTE_BASE_TEXTURE_2D) want->maxTextureDimension2D=rows;
}
// WebGPU promises every shader eight storage buffers of 128 MiB. Ask for what this
// adapter has instead: up to 4 GiB, where 32-bit addresses end, and the 16
// resources that bs_dispatch_inputs can bind.
void bs_raise(WGPUAdapter adapter,WGPULimits *want) {
  WGPULimits have=WGPU_LIMITS_INIT;
  if (wgpuAdapterGetLimits(adapter,&have)!=WGPUStatus_Success) return;
  const uint64_t most=UINT32_MAX&~3u;
  raise_pages(adapter,want);
  want->maxStorageBufferBindingSize=lift(128u<<20,have.maxStorageBufferBindingSize,most);
  want->maxBufferSize=lift(256u<<20,have.maxBufferSize,most);
  want->maxStorageBuffersPerShaderStage=(uint32_t)lift(8,have.maxStorageBuffersPerShaderStage,16);
}
static void measure(Compute *g) {
  WGPULimits l=WGPU_LIMITS_INIT;
  bool ok=wgpuDeviceGetLimits(g->device,&l)==WGPUStatus_Success;
  uint64_t n=l.maxStorageBufferBindingSize<l.maxBufferSize ? l.maxStorageBufferBindingSize : l.maxBufferSize;
  g->storage=ok ? (size_t)(n&~3ull) : 128u<<20;
  g->slots=ok ? l.maxStorageBuffersPerShaderStage : 8;
}
// A canvas device on loan, with the limits that bs_reserve checks. The caller releases the queue.
Compute bs_borrow(WGPUInstance instance,WGPUDevice device) {
  Compute g={.instance=instance,.device=device,.queue=wgpuDeviceGetQueue(device)};
  measure(&g);
  return g;
}
void bs_limits(Compute *g) {
  measure(g);
  if (getenv("BLOODSHOT_GPU_INFO"))
    fprintf(stderr,"compute: storage=%zu MiB, %u storage buffers per shader\n",g->storage>>20,g->slots);
}
#ifndef _WIN32
#include <pthread.h>
enum { MaxReleaseHooks=8 };
typedef struct {
  Compute gpu;
  atomic_int lost; // 0 = live, 1 = recording message, 2 = latched
  char lost_msg[sizeof ((Compute *)0)->error];
  // wgpu-native v29 rejects the internal error-scope filter, so driver-level
  // internal errors only arrive through the uncaptured callback.
  atomic_int uncaptured; // 0 = none, 1 = recording message, 2 = latched
  char uncaptured_msg[sizeof ((Compute *)0)->error];
  void (*on_release[MaxReleaseHooks])(void);
  unsigned release_count;
} ComputeSlot;
static _Thread_local ComputeSlot tls_compute;
static pthread_once_t compute_once=PTHREAD_ONCE_INIT;
static pthread_key_t compute_key;
static bool compute_key_ok;
static bool is_lost(Compute *gpu) {
  if (gpu!=&tls_compute.gpu) return false;
  int st=atomic_load_explicit(&tls_compute.lost,memory_order_acquire);
  if (!st) return false;
  if (st==2 && tls_compute.lost_msg[0])
    memcpy(gpu->error,tls_compute.lost_msg,sizeof gpu->error);
  else if (!gpu->error[0])
    strcpy(gpu->error,"wgpu compute device lost");
  return true;
}
static bool take_uncaptured(Compute *gpu) {
  if (gpu!=&tls_compute.gpu) return false;
  int st=atomic_load_explicit(&tls_compute.uncaptured,memory_order_acquire);
  if (!st) return false;
  if (!gpu->error[0]) {
    if (st==2 && tls_compute.uncaptured_msg[0])
      memcpy(gpu->error,tls_compute.uncaptured_msg,sizeof gpu->error);
    else
      strcpy(gpu->error,"wgpu: uncaptured compute error");
  }
  if (st==2) atomic_store_explicit(&tls_compute.uncaptured,0,memory_order_release);
  return true;
}
static void adapter(WGPURequestAdapterStatus st,WGPUAdapter a,WGPUStringView msg,void *ctx,void *) {
  Wait *w=ctx;
  w->adapter=a;
  finish(w,st==WGPURequestAdapterStatus_Success && a,msg,"no Vulkan compute adapter: ");
}
static void device(WGPURequestDeviceStatus st,WGPUDevice d,WGPUStringView msg,void *ctx,void *) {
  Wait *w=ctx;
  bool ok=st==WGPURequestDeviceStatus_Success && d;
  if (ok) w->gpu->device=d;
  else if (d) wgpuDeviceRelease(d);
  finish(w,ok,msg,"cannot create Vulkan compute device: ");
}
static void device_lost(WGPUDevice const *,WGPUDeviceLostReason reason,WGPUStringView m,void *ctx,void *) {
  if (reason==WGPUDeviceLostReason_Destroyed ||
      reason==WGPUDeviceLostReason_CallbackCancelled ||
      reason==WGPUDeviceLostReason_FailedCreation)
    return;
  ComputeSlot *slot=ctx;
  if (!slot) return;
  int expected=0;
  if (!atomic_compare_exchange_strong_explicit(&slot->lost,&expected,1,memory_order_acq_rel,memory_order_acquire))
    return;
  const char *prefix="wgpu compute device lost";
  size_t len=m.data ? (m.length==WGPU_STRLEN ? strlen(m.data) : m.length) : 0;
  if (len) {
    size_t max_msg=sizeof slot->lost_msg-strlen(prefix)-3;
    if (len>max_msg) len=max_msg;
    snprintf(slot->lost_msg,sizeof slot->lost_msg,"%s: %.*s",prefix,(int)len,m.data);
  } else {
    snprintf(slot->lost_msg,sizeof slot->lost_msg,"%s (reason=%u)",prefix,(unsigned)reason);
  }
  fprintf(stderr,"%s\n",slot->lost_msg);
  atomic_store_explicit(&slot->lost,2,memory_order_release);
}
static void uncaptured(WGPUDevice const *,WGPUErrorType type,WGPUStringView m,void *ctx,void *) {
  if (type==WGPUErrorType_NoError) return;
  size_t len=view_len(m);
  fprintf(stderr,"wgpu compute: %.*s\n",(int)(len<4096 ? len : 4096),m.data ? m.data : "");
  ComputeSlot *slot=ctx;
  if (!slot) return;
  int expected=0;
  if (!atomic_compare_exchange_strong_explicit(&slot->uncaptured,&expected,1,memory_order_acq_rel,memory_order_acquire))
    return;
  if (len) {
    size_t max_msg=sizeof slot->uncaptured_msg-7;
    if (len>max_msg) len=max_msg;
    snprintf(slot->uncaptured_msg,sizeof slot->uncaptured_msg,"wgpu: %.*s",(int)len,m.data);
  } else {
    snprintf(slot->uncaptured_msg,sizeof slot->uncaptured_msg,"wgpu: uncaptured error (type=%u)",(unsigned)type);
  }
  atomic_store_explicit(&slot->uncaptured,2,memory_order_release);
}
// Never lose the tracer over ray queries: ask again without them.
static bool refused(Compute *g,WGPUDeviceDescriptor *dd) {
  if (!g->queries || is_lost(g)) return false;
  fprintf(stderr,"compute: no device with ray queries (%s)\n",g->error);
  g->queries=false;
  g->error[0]=0;
  dd->requiredFeatureCount--;
  return true;
}
Compute *bs_compute(void) {
  Compute *g=&tls_compute.gpu;
  if (is_lost(g)) {
    compute_shutdown_slot(&tls_compute);
    return g;
  }
  if (g->device) {
    g->error[0]=0;
    int latched=2;
    atomic_compare_exchange_strong_explicit(&tls_compute.uncaptured,&latched,0,memory_order_acq_rel,memory_order_acquire);
    return g;
  }
  if (g->error[0]) return g;
  WGPUInstanceDescriptor desc;
  WGPUInstanceExtras extras;
  bs_configure_compute_instance(&desc,&extras,getenv("WGPU_ALLOW_UNDERLYING_NONCOMPLIANT_ADAPTER"));
  g->instance=wgpuCreateInstance(&desc);
  if (!g->instance) { strcpy(g->error,"cannot initialize wgpu"); return g; }
  Wait w={.gpu=g};
  if (bs_gpu_asked()) {
    w.adapter=bs_gpu_adapter(g->instance,WGPUBackendType_Vulkan,g->error,sizeof g->error);
    if (!w.adapter) goto done;
  } else {
    WGPURequestAdapterOptions options=WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    options.backendType=WGPUBackendType_Vulkan;
    options.powerPreference=WGPUPowerPreference_HighPerformance;
    WGPURequestAdapterCallbackInfo acb=WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    acb.mode=WGPUCallbackMode_AllowSpontaneous;
    acb.callback=adapter; acb.userdata1=&w;
    wgpuInstanceRequestAdapter(g->instance,&options,acb);
    if (!wait(&w)) goto done;
  }
  WGPUAdapterInfo info=WGPU_ADAPTER_INFO_INIT;
  if (wgpuAdapterGetInfo(w.adapter,&info)==WGPUStatus_Success) {
    g->software=info.adapterType==WGPUAdapterType_CPU;
    // Cap device/description slices so the trailing ", type=%u" is never cut off.
    size_t dev_len=view_len(info.device),desc_len=view_len(info.description);
    if (dev_len>112) dev_len=112;
    if (desc_len>104) desc_len=104;
    snprintf(g->adapter,sizeof g->adapter,"%s %.*s (%.*s), type=%u%s",
             info.backendType==WGPUBackendType_Vulkan ? "Vulkan" : "wgpu",
             (int)dev_len,info.device.data ? info.device.data : "",
             (int)desc_len,info.description.data ? info.description.data : "",
             info.adapterType,g->software ? " CPU" : "");
    wgpuAdapterInfoFreeMembers(info);
    if (getenv("BLOODSHOT_GPU_INFO")) fprintf(stderr,"compute: %s\n",g->adapter);
  } else g->software=true;
  WGPUDeviceDescriptor dd=WGPU_DEVICE_DESCRIPTOR_INIT;
  dd.deviceLostCallbackInfo.mode=WGPUCallbackMode_AllowSpontaneous;
  dd.deviceLostCallbackInfo.callback=device_lost;
  dd.deviceLostCallbackInfo.userdata1=&tls_compute;
  dd.uncapturedErrorCallbackInfo.callback=uncaptured;
  dd.uncapturedErrorCallbackInfo.userdata1=&tls_compute;
  WGPULimits limits=WGPU_LIMITS_INIT;
  if (g->software) raise_pages(w.adapter,&limits);
  else bs_raise(w.adapter,&limits);
  dd.requiredLimits=&limits;
  WGPURequestDeviceCallbackInfo dcb=WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
  dcb.mode=WGPUCallbackMode_AllowSpontaneous;
  dcb.callback=device; dcb.userdata1=&w;
  WGPUFeatureName features[2];
  dd.requiredFeatures=features;
  if (bs_shader_cache_wanted(w.adapter)) features[dd.requiredFeatureCount++]=(WGPUFeatureName)WGPUNativeFeature_PipelineCache;
#ifdef WGPU_NATIVE_ACCELERATION_STRUCTURES
  // BLOODSHOT_RAY_QUERY=0 keeps the compute shader's own traversal.
  const char *want=getenv("BLOODSHOT_RAY_QUERY");
  const WGPUFeatureName rays=(WGPUFeatureName)WGPUNativeFeature_RayQuery;
  if (!g->software && wgpuAdapterHasFeature(w.adapter,rays)) {
    if (getenv("BLOODSHOT_GPU_INFO")) fprintf(stderr,"compute: ray queries available\n");
    g->queries=!(want && !strcmp(want,"0"));
    if (g->queries) features[dd.requiredFeatureCount++]=rays; // Last, so refused() can drop it.
  }
#endif
  bool ok;
  do {
    w.done=false;
    wgpuAdapterRequestDevice(w.adapter,&dd,dcb);
    ok=wait(&w);
  } while (!ok && refused(g,&dd));
  if (ok) {
    g->queue=wgpuDeviceGetQueue(g->device);
    if (!g->queue) {
      wgpuDeviceRelease(g->device);
      g->device=NULL;
      strcpy(g->error,"cannot create Vulkan compute queue");
    } else bs_limits(g);
  }
done:
  if (is_lost(g)) {
    if (g->queue) { wgpuQueueRelease(g->queue); g->queue=NULL; }
    if (g->device) { wgpuDeviceRelease(g->device); g->device=NULL; }
  }
  if (w.adapter) wgpuAdapterRelease(w.adapter);
  if (!g->device && g->instance) { wgpuInstanceRelease(g->instance); g->instance=NULL; }
  if (g->device) {
    pthread_once(&compute_once,compute_init_teardown);
    if (compute_key_ok) pthread_setspecific(compute_key,&tls_compute);
  }
  return g;
}
#else
static bool is_lost(Compute *) { return false; }
static bool take_uncaptured(Compute *) { return false; }
void bs_compute_on_release(void (*)(void)) {}
#endif
uint32_t bs_compute_max_texture_2d(void) {
  Compute *g=bs_compute();
  if (!g || !g->device || is_lost(g)) return 8192u;
  WGPULimits limits=WGPU_LIMITS_INIT;
  if (wgpuDeviceGetLimits(g->device,&limits)==WGPUStatus_Success &&
      limits.maxTextureDimension2D!=WGPU_LIMIT_U32_UNDEFINED &&
      limits.maxTextureDimension2D>8192u)
    return limits.maxTextureDimension2D;
  return 8192u;
}
uint64_t bs_compute_max_storage_bytes(void) {
  Compute *g=bs_compute();
  return !g || !g->device || is_lost(g) ? BS_STORAGE_LIMIT : g->storage;
}
static void checked(WGPUPopErrorScopeStatus status,WGPUErrorType type,WGPUStringView m,void *ctx,void *) {
  finish(ctx,status==WGPUPopErrorScopeStatus_Success && type==WGPUErrorType_NoError,m,"wgpu: ");
}
void bs_push(Compute *gpu) {
  if (!gpu || !gpu->device || is_lost(gpu)) return;
  wgpuDevicePushErrorScope(gpu->device,WGPUErrorFilter_OutOfMemory);
  wgpuDevicePushErrorScope(gpu->device,WGPUErrorFilter_Validation);
}
bool bs_pop(Compute *gpu) {
  if (!gpu || !gpu->device || is_lost(gpu)) return false;
  bool ok=true;
  for (int j=0;j<2;j++) {
    Wait w={.gpu=gpu,.poll=!gpu->instance};
    WGPUPopErrorScopeCallbackInfo cb=WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
    cb.mode=WGPUCallbackMode_AllowSpontaneous;
    cb.callback=checked; cb.userdata1=&w;
    wgpuDevicePopErrorScope(gpu->device,cb);
    if (!wait(&w)) ok=false;
  }
  bool lost=is_lost(gpu);
  bool uncap=take_uncaptured(gpu);
  return ok && !lost && !uncap;
}
// Takes over the module and the error scopes pushed before its creation.
static WGPUComputePipeline arm(Compute *gpu,WGPUShaderModule m,const char *entry) {
  if (!bs_pop(gpu) || !m) { if (m) wgpuShaderModuleRelease(m); return NULL; }
  WGPUComputePipelineDescriptor pd=WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
  pd.compute.module=m;
  if (entry) pd.compute.entryPoint=(WGPUStringView){entry,strlen(entry)};
  bs_push(gpu);
  WGPUComputePipeline pipe=wgpuDeviceCreateComputePipeline(gpu->device,&pd);
  wgpuShaderModuleRelease(m);
  if (!bs_pop(gpu)) { if (pipe) wgpuComputePipelineRelease(pipe); return NULL; }
  return pipe;
}
WGPUComputePipeline bs_pipeline(Compute *gpu,const WGPUShaderModuleDescriptor *md,const char *entry) {
  if (!gpu || !gpu->device || is_lost(gpu)) return NULL;
  bs_push(gpu);
  return arm(gpu,wgpuDeviceCreateShaderModule(gpu->device,md),entry);
}
typedef struct {
  Compute *gpu;
  WGPUShaderModule module;
  const char *const *entries;
  WGPUComputePipeline *pipes;
  ShaderCache cache;
} Kernels;
static void kernel(void *ptr,unsigned j) {
  Kernels *k=ptr;
  WGPUComputePipelineDescriptor pd=WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
  pd.compute.module=k->module;
  pd.compute.entryPoint=(WGPUStringView){k->entries[j],strlen(k->entries[j])};
  k->pipes[j]=bs_shader_cache_pipeline(k->gpu,&k->cache,&pd);
}
// Compiles several entry points of one source, each on its own thread: a driver
// can take many seconds for one. All of them succeed, or none is returned.
// Source with ray queries validates its own rays: wgpu's tracking of each query
// costs a sixth of a trace. Bounds checks and loop limits stay.
bool bs_kernels(Compute *gpu,const char *source,bool queries,const char *const *entries,
                WGPUComputePipeline *pipes,unsigned count) {
  if (!gpu || !gpu->device || is_lost(gpu)) return false;
  WGPUShaderSourceWGSL wgsl=WGPU_SHADER_SOURCE_WGSL_INIT;
  wgsl.code=(WGPUStringView){source,strlen(source)};
  WGPUShaderModuleDescriptor md=WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
  md.nextInChain=&wgsl.chain;
  bs_push(gpu);
  WGPUShaderModule module=queries
    ? wgpuDeviceCreateShaderModuleTrusted(gpu->device,&md,WGPUShaderRuntimeChecks_BoundsChecks|WGPUShaderRuntimeChecks_ForceLoopBounding)
    : wgpuDeviceCreateShaderModule(gpu->device,&md);
  if (!bs_pop(gpu) || !module) { if (module) wgpuShaderModuleRelease(module); return false; }
  for (unsigned j=0;j<count;j++) pipes[j]=NULL;
  // Error scopes belong to the device, so one pair covers all the threads.
  bs_push(gpu);
  Kernels k={gpu,module,entries,pipes,bs_shader_cache_open(gpu,source,entries,count)};
  bs_rows(count,kernel,&k);
  bool ok=bs_pop(gpu);
  wgpuShaderModuleRelease(module);
  for (unsigned j=0;j<count;j++) ok=ok && pipes[j];
  bs_shader_cache_close(&k.cache,ok);
  if (!ok) for (unsigned j=0;j<count;j++) if (pipes[j]) { wgpuComputePipelineRelease(pipes[j]); pipes[j]=NULL; }
  return ok;
}
WGPUComputePipeline bs_wgsl(Compute *gpu,const char *source,const char *entry) {
  WGPUComputePipeline pipe;
  return bs_kernels(gpu,source,false,&entry,&pipe,1) ? pipe : NULL;
}
void bs_release(Storage *b) {
  if (b->handle) wgpuBufferRelease(b->handle);
  *b=(Storage){0};
}
bool bs_reserve(Compute *gpu,Storage *buf,size_t n,WGPUBufferUsage usage) {
  if (!gpu || !gpu->device || is_lost(gpu)) return false;
  if (!n || n>gpu->storage || (n&3)) {
    snprintf(gpu->error,sizeof gpu->error,"wgpu storage buffer of %zu B outside aligned %zu MiB limit",
             n,gpu->storage>>20);
    return false;
  }
  if (buf->size>=n) return true;
  WGPUBufferDescriptor bd=WGPU_BUFFER_DESCRIPTOR_INIT;
  bd.size=n; bd.usage=usage;
  bs_push(gpu);
  WGPUBuffer b=wgpuDeviceCreateBuffer(gpu->device,&bd);
  if (!bs_pop(gpu) || !b) { if (b) wgpuBufferRelease(b); return false; }
  bs_release(buf);
  *buf=(Storage){b,n};
  return true;
}
bool bs_upload(Compute *gpu,Storage *b,const void *data,size_t n) {
  if (!bs_reserve(gpu,b,n,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst) || !gpu->queue) return false;
  wgpuQueueWriteBuffer(gpu->queue,b->handle,0,data,n);
  return true;
}
// Submits the commands so far, waits for them and opens the next encoder.
// Call it between bs_push and bs_pop. wgpu aborts the process when it is given
// an invalid command buffer, so recording errors have to surface first.
bool bs_flush(Compute *gpu,WGPUCommandEncoder *enc) {
  WGPUCommandBuffer cb=wgpuCommandEncoderFinish(*enc,NULL);
  wgpuCommandEncoderRelease(*enc);
  *enc=NULL;
  bool ok=bs_pop(gpu) && cb;
  bs_push(gpu);
  if (ok) {
    wgpuQueueSubmit(gpu->queue,1,&cb);
    wgpuDevicePoll(gpu->device,true,NULL);
    if (gpu->instance) wgpuInstanceProcessEvents(gpu->instance);
    ok=bs_pop(gpu);
    bs_push(gpu);
  }
  if (cb) wgpuCommandBufferRelease(cb);
  if (ok) *enc=wgpuDeviceCreateCommandEncoder(gpu->device,NULL);
  return *enc!=NULL;
}
bool bs_dispatch(Compute *gpu,WGPUCommandEncoder enc,WGPUComputePipeline pipe,
                 const Binding *args,unsigned count,unsigned nx,unsigned ny,unsigned nz) {
  // Up to eight storage buffers and one batch uniform.
  if (count>9) return false;
  return bs_dispatch_mask(gpu,enc,pipe,args,(1u<<count)-1u,nx,ny,nz);
}
bool bs_dispatch_mask(Compute *gpu,WGPUCommandEncoder enc,WGPUComputePipeline pipe,
                      const Binding *args,unsigned mask,unsigned nx,unsigned ny,unsigned nz) {
  return bs_dispatch_inputs(gpu,enc,pipe,args,mask,NULL,nx,ny,nz);
}
bool bs_dispatch_inputs(Compute *gpu,WGPUCommandEncoder enc,WGPUComputePipeline pipe,
                        const Binding *args,unsigned mask,const Extras *extra,unsigned nx,unsigned ny,unsigned nz) {
  if (!gpu || !gpu->device || is_lost(gpu) || !pipe || !enc || (mask&~511u) || (mask && !args) || !nx || !ny || !nz || nx>65535 || ny>65535 || nz>65535)
    return false;
  WGPUBindGroupEntry entries[16];
  unsigned count=0;
  for (unsigned j=0;mask;j++,mask>>=1) {
    if (!(mask&1)) continue;
    if (!args[j].storage.handle || args[j].offset>=args[j].storage.size) return false;
    WGPUBindGroupEntry *item=entries+count++;
    *item=(WGPUBindGroupEntry)WGPU_BIND_GROUP_ENTRY_INIT;
    item->binding=j;
    item->buffer=args[j].storage.handle;
    item->offset=args[j].offset;
    item->size=args[j].storage.size-args[j].offset;
  }
  if (extra) {
    if (extra->count>7) return false;
    memcpy(entries+count,extra->entries,extra->count*sizeof *entries);
    count+=extra->count;
  }
  WGPUBindGroupDescriptor bg=WGPU_BIND_GROUP_DESCRIPTOR_INIT;
  bg.layout=wgpuComputePipelineGetBindGroupLayout(pipe,0);
  if (!bg.layout) return false;
  bg.entries=entries; bg.entryCount=count;
  WGPUBindGroup group=wgpuDeviceCreateBindGroup(gpu->device,&bg);
  wgpuBindGroupLayoutRelease(bg.layout);
  if (!group) return false;
  WGPUComputePassEncoder pass=wgpuCommandEncoderBeginComputePass(enc,NULL);
  if (pass) {
    wgpuComputePassEncoderSetPipeline(pass,pipe);
    wgpuComputePassEncoderSetBindGroup(pass,0,group,0,NULL);
    wgpuComputePassEncoderDispatchWorkgroups(pass,nx,ny,nz);
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
  }
  wgpuBindGroupRelease(group);
  return pass!=NULL;
}
static void mapped(WGPUMapAsyncStatus status,WGPUStringView msg,void *ctx,void *) {
  finish(ctx,status==WGPUMapAsyncStatus_Success,msg,"wgpu readback failed: ");
}
static bool settle(Compute *g,WGPUBuffer staging,WGPUMapMode mode,size_t total) {
  Wait w={.gpu=g,.poll=true};
  WGPUBufferMapCallbackInfo mc=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
  // Loaned UI devices have no exposed instance; DevicePoll delivers
  // spontaneous callbacks without touching the offscreen compute device.
  mc.mode=g->instance ? WGPUCallbackMode_AllowProcessEvents : WGPUCallbackMode_AllowSpontaneous;
  mc.callback=mapped; mc.userdata1=&w;
  wgpuBufferMapAsync(staging,mode,0,total,mc);
  if (wait(&w)) return true;
  if (w.ok) wgpuBufferUnmap(staging);
  return false;
}
// Submit `enc` and wait until the first `total` bytes of `staging` are readable.
static const void *map(Compute *g,WGPUCommandEncoder enc,Storage staging,size_t total) {
  WGPUCommandBuffer cb=wgpuCommandEncoderFinish(enc,NULL);
  if (!cb) {
    if (!g->error[0]) strcpy(g->error,"wgpu readback failed: cannot finish command encoder");
    return NULL;
  }
  wgpuQueueSubmit(g->queue,1,&cb);
  wgpuCommandBufferRelease(cb);
  if (!settle(g,staging.handle,WGPUMapMode_Read,total)) return NULL;
  const void *p=wgpuBufferGetConstMappedRange(staging.handle,0,total);
  if (!p) {
    if (!g->error[0]) strcpy(g->error,"wgpu readback failed: null mapped range");
    wgpuBufferUnmap(staging.handle);
  }
  return p;
}
// Read in place, then hand the staging buffer back with bs_unmap.
const void *bs_map(Compute *g,WGPUCommandEncoder enc,Storage from,Storage staging,size_t n) {
  if (!g || !g->device || !g->queue || is_lost(g) || !enc || !n || (n&3) || n>from.size || n>staging.size) return NULL;
  wgpuCommandEncoderCopyBufferToBuffer(enc,from.handle,0,staging.handle,0,n);
  return map(g,enc,staging,n);
}
// Fill in place, on any threads, instead of through wgpuQueueWriteBuffer's serial
// copy. Unmap before submitting the copy out of it.
void *bs_map_write(Compute *g,Storage *staging,size_t n) {
  if (!bs_reserve(g,staging,n,WGPUBufferUsage_MapWrite|WGPUBufferUsage_CopySrc) ||
      !settle(g,staging->handle,WGPUMapMode_Write,n)) return NULL;
  void *p=wgpuBufferGetMappedRange(staging->handle,0,n);
  if (!p) wgpuBufferUnmap(staging->handle);
  return p;
}
void bs_unmap(Storage staging) { wgpuBufferUnmap(staging.handle); }
bool bs_read_rect(Compute *g,WGPUCommandEncoder enc,Storage from,Storage staging,void *result,
                  size_t row_bytes,size_t x_off,size_t y_off,size_t copy_bytes,unsigned rows) {
  if (!g || !g->device || !g->queue || is_lost(g) || !enc || !result || !rows || (copy_bytes&3) || (x_off&3) || (row_bytes&3) ||
      copy_bytes>row_bytes || x_off>row_bytes-copy_bytes) return false;
  if (copy_bytes && (size_t)rows>SIZE_MAX/copy_bytes) return false;
  size_t total=(size_t)rows*copy_bytes;
  if (row_bytes && (y_off>SIZE_MAX-rows || y_off+rows>SIZE_MAX/row_bytes)) return false;
  if ((y_off+rows)*row_bytes>from.size || total>staging.size ||
      (total && (!from.handle || !staging.handle))) return false;
  if (copy_bytes==row_bytes) {
    wgpuCommandEncoderCopyBufferToBuffer(enc,from.handle,y_off*row_bytes,staging.handle,0,total);
  } else if (total) {
    for (unsigned r=0;r<rows;r++)
      wgpuCommandEncoderCopyBufferToBuffer(enc,from.handle,(y_off+r)*row_bytes+x_off,
                                           staging.handle,(size_t)r*copy_bytes,copy_bytes);
  }
  const uint8_t *p=map(g,enc,staging,total);
  if (!p) return false;
  uint8_t *dst=result;
  if (copy_bytes==row_bytes) memcpy(dst+y_off*row_bytes,p,total);
  else for (unsigned r=0;r<rows;r++)
    memcpy(dst+(y_off+r)*row_bytes+x_off,p+(size_t)r*copy_bytes,copy_bytes);
  bs_unmap(staging);
  return !is_lost(g);
}
bool bs_read(Compute *g,WGPUCommandEncoder enc,Storage from,Storage staging,void *result,size_t n) {
  return bs_read_rect(g,enc,from,staging,result,n,0,0,n,1);
}
