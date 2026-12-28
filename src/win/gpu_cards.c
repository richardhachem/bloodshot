// The DXGI side of ../linux/gpu_cards.c: every hardware adapter in the order that wgpu's
// D3D12 backend reads them, with the PCI address from the kernel graphics driver.
#define COBJMACROS
#include "../linux/gpu_cards.h"
#include <windows.h>
#include <winternl.h>
#include <dxgi1_4.h>
#include <d3dkmthk.h>
#include <stdio.h>
#include <string.h>

static bool pci_address(LUID luid, uint32_t pci[4]) {
  D3DKMT_OPENADAPTERFROMLUID open = {.AdapterLuid = luid};
  if (D3DKMTOpenAdapterFromLuid(&open) < 0) return false;
  D3DKMT_ADAPTERADDRESS at = {0};
  D3DKMT_QUERYADAPTERINFO query = {
      .hAdapter = open.hAdapter,
      .Type = KMTQAITYPE_ADAPTERADDRESS,
      .pPrivateDriverData = &at,
      .PrivateDriverDataSize = sizeof at,
  };
  bool ok = D3DKMTQueryAdapterInfo(&query) >= 0;
  D3DKMT_CLOSEADAPTER close = {.hAdapter = open.hAdapter};
  D3DKMTCloseAdapter(&close);
  // Virtual display adapters answer with all bits set.
  if (!ok || at.BusNumber > 255 || at.DeviceNumber > 31 || at.FunctionNumber > 7 ||
      (!at.BusNumber && !at.DeviceNumber))
    return false;
  pci[0] = 0;
  pci[1] = at.BusNumber;
  pci[2] = at.DeviceNumber;
  pci[3] = at.FunctionNumber;
  return true;
}
void bs_dxgi_cards(GpuCards *out) {
  out->count = 0;
  IDXGIFactory4 *factory = NULL;
  if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory4, (void **)&factory))) return;
  IDXGIAdapter1 *adapter = NULL;
  for (UINT i = 0; out->count < GpuCardMax &&
                   SUCCEEDED(IDXGIFactory4_EnumAdapters1(factory, i, &adapter)); i++) {
    DXGI_ADAPTER_DESC1 desc = {0};
    LARGE_INTEGER version = {0};
    HRESULT got = IDXGIAdapter1_GetDesc1(adapter, &desc);
    HRESULT versioned = IDXGIAdapter1_CheckInterfaceSupport(adapter, &IID_IDXGIDevice, &version);
    IDXGIAdapter1_Release(adapter);
    // 0x1414: Microsoft's software renderer, which can claim to be hardware.
    if (FAILED(got) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) || desc.VendorId == 0x1414) continue;
    GpuCard *c = &out->card[out->count++];
    *c = (GpuCard){.vendor = desc.VendorId, .device = desc.DeviceId, .has_luid = true,
                   .memory = desc.DedicatedVideoMemory};
    // DXGI does not say which cards are integrated; those reserve little memory of their own.
    c->kind = desc.DedicatedVideoMemory < (512ull << 20) ? GpuIntegrated : GpuDiscrete;
    memcpy(c->luid, &desc.AdapterLuid, sizeof c->luid);
    c->has_pci = pci_address(desc.AdapterLuid, c->pci);
    WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, c->name, sizeof c->name, NULL, NULL);
    if (SUCCEEDED(versioned))
      snprintf(c->driver, sizeof c->driver, "%u.%u.%u.%u", HIWORD(version.HighPart),
               LOWORD(version.HighPart), HIWORD(version.LowPart), LOWORD(version.LowPart));
  }
  IDXGIFactory4_Release(factory);
}
