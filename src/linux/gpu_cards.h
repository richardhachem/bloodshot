// The graphics cards of this PC, in PCI order, and the one BLOODSHOT_GPU asks for.
//
// wgpu names an adapter but not its slot, so two identical cards look the same, and a
// Vulkan driver can list one card twice. These lists are read from Vulkan (and DXGI on
// Windows) with the PCI address, then matched to wgpu's own list by name and position.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>

enum { GpuCardMax = 32 };
// Higher is what wgpu prefers for HighPerformance.
typedef enum { GpuSoftware, GpuVirtual, GpuOther, GpuIntegrated, GpuDiscrete } GpuKind;
typedef struct {
  char name[256], driver[256];
  uint32_t vendor,device;
  GpuKind kind;
  bool has_pci,has_luid,has_uuid;
  uint32_t pci[4]; // domain, bus, device, function
  uint8_t luid[8],uuid[16];
  uint64_t memory;
} GpuCard;
typedef struct {
  GpuCard card[GpuCardMax];
  unsigned count;
} GpuCards;

#pragma GCC visibility push(hidden)
// True when BLOODSHOT_GPU has a value.
bool bs_gpu_asked(void);
// The asked card's adapter in this instance, or NULL with the reason in err.
WGPUAdapter bs_gpu_adapter(WGPUInstance instance,WGPUBackendType backend,char *err,size_t cap);
// The card that traces: the asked one, or the one wgpu takes on its own.
bool bs_gpu_current(GpuCard *out,char *err,size_t cap);
// Checks BLOODSHOT_GPU, and points NVENC in child processes at the same card.
bool bs_gpu_ready(char *err,size_t cap);
#ifdef _WIN32
void bs_dxgi_cards(GpuCards *out);
#endif
#pragma GCC visibility pop
