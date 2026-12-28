// Compiled pipelines on disk, for every film on this computer. The driver has a cache
// of its own, but keeps it apart for each executable, so each new film pays again.
// Folder: BLOODSHOT_VULKAN_CACHE, or bloodshot/vulkan in $XDG_CACHE_HOME, ~/.cache or
// %LOCALAPPDATA%. It holds up to 256 MB, the least recently used files go first. It can be
// copied to a computer with the same GPU and driver. BLOODSHOT_NO_CACHE=1 turns it off.
#pragma once
#include "compute.h"

typedef struct {
  uint64_t key;
  void *bytes; // As loaded, to see whether the driver added anything.
  size_t size;
  struct WGPUPipelineCacheImpl *live;
  intptr_t turn; // Held while this process compiles what others wait for.
} ShaderCache;
#pragma GCC visibility push(hidden)
// Whether to request WGPUNativeFeature_PipelineCache for a device.
bool bs_shader_cache_wanted(WGPUAdapter adapter);
// Around the creation of the pipelines for `entries` of `source`. No failure here
// reaches the caller: without a usable file the driver compiles as usual.
ShaderCache bs_shader_cache_open(Compute *gpu,const char *source,const char *const *entries,unsigned count);
WGPUComputePipeline bs_shader_cache_pipeline(Compute *gpu,const ShaderCache *cache,
                                             const WGPUComputePipelineDescriptor *desc);
void bs_shader_cache_close(ShaderCache *cache,bool compiled);
#pragma GCC visibility pop
