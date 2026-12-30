// Headless compute, independent of the UI swapchain and its submission
// deadline. A thread owns its device and pipelines. Callers own all buffers.
#pragma once
#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>
#include <stdint.h>
#include <stddef.h>

typedef struct {
  WGPUInstance instance;
  WGPUDevice device;
  WGPUQueue queue;
  bool software,queries; // queries: hardware ray queries, with the structures to feed them
  size_t storage;        // bytes in one storage buffer
  unsigned slots;        // storage buffers in one shader
  char adapter[256];
  char error[2048];
} Compute;

typedef struct {
  WGPUBuffer handle;
  size_t size;
} Storage;

typedef struct {
  WGPUBindGroupEntry entries[7];
  unsigned count;
} Extras;
typedef struct {
  Storage storage;
  size_t offset;
} Binding;
#define BS_STORAGE_LIMIT (128ull << 20)
#define BS_STORAGE_MAX   ((1ull << 31) - 256ull)
#pragma GCC visibility push(hidden)
Compute *bs_compute(void);
void bs_compute_on_release(void (*fn)(void));
void bs_raise(WGPUAdapter adapter,WGPULimits *want);
void bs_limits(Compute *gpu);
Compute bs_borrow(WGPUInstance instance,WGPUDevice device);
uint32_t bs_compute_max_texture_2d(void);
uint64_t bs_compute_max_storage_bytes(void);
WGPUComputePipeline bs_pipeline(Compute *gpu,const WGPUShaderModuleDescriptor *md,const char *entry);
WGPUComputePipeline bs_wgsl(Compute *gpu,const char *source,const char *entry);
bool bs_kernels(Compute *gpu,const char *source,bool queries,const char *const *entries,
                WGPUComputePipeline *pipes,unsigned count);
void bs_release(Storage *buf);
bool bs_reserve(Compute *gpu,Storage *buf,size_t size,WGPUBufferUsage usage);
bool bs_upload(Compute *gpu,Storage *buf,const void *bytes,size_t size);
void bs_push(Compute *gpu);
bool bs_pop(Compute *gpu);
bool bs_flush(Compute *gpu,WGPUCommandEncoder *enc);
bool bs_dispatch(Compute *gpu,WGPUCommandEncoder enc,WGPUComputePipeline pipe,
                 const Binding *args,unsigned count,unsigned nx,unsigned ny,unsigned nz);
bool bs_dispatch_mask(Compute *gpu,WGPUCommandEncoder enc,WGPUComputePipeline pipe,
                      const Binding *args,unsigned mask,unsigned nx,unsigned ny,unsigned nz);
bool bs_dispatch_inputs(Compute *gpu,WGPUCommandEncoder enc,WGPUComputePipeline pipe,
                        const Binding *args,unsigned mask,const Extras *extra,unsigned nx,unsigned ny,unsigned nz);
const void *bs_map(Compute *gpu,WGPUCommandEncoder enc,Storage from,Storage staging,size_t n);
void *bs_map_write(Compute *gpu,Storage *staging,size_t n);
void bs_unmap(Storage staging);
bool bs_read(Compute *gpu,WGPUCommandEncoder enc,Storage from,Storage staging,void *result,size_t n);
bool bs_read_rect(Compute *gpu,WGPUCommandEncoder enc,Storage from,Storage staging,void *result,
                  size_t row_bytes,size_t x_off,size_t y_off,size_t copy_bytes,unsigned rows);
#pragma GCC visibility pop
