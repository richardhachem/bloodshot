// Lists the graphics cards and finds the one BLOODSHOT_GPU names. See gpu_cards.h.
#define _GNU_SOURCE
#include "gpu_cards.h"
#include "vulkan_abi.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include "../win/compat.h"
#include <windows.h>
#else
#include <dlfcn.h>
#include <pthread.h>
#endif

static VkProcFn loader(void) {
#ifdef _WIN32
  HMODULE lib=LoadLibraryExW(L"vulkan-1.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
  return lib ? (VkProcFn)(void *)GetProcAddress(lib,"vkGetInstanceProcAddr") : NULL;
#else
  void *lib=dlopen("libvulkan.so.1",RTLD_NOW|RTLD_LOCAL);
  return lib ? (VkProcFn)dlsym(lib,"vkGetInstanceProcAddr") : NULL;
#endif
}
static bool has_pci_info(VkExtensionsFn list,VkPhysicalDevice device) {
  uint32_t n=0;
  if (!list || list(device,NULL,&n,NULL) || !n) return false;
  VkExtension *all=calloc(n,sizeof *all);
  bool found=false;
  if (all && list(device,NULL,&n,all)>=0)
    for (uint32_t i=0;i<n && !found;i++) found=!strcmp(all[i].name,"VK_EXT_pci_bus_info");
  free(all);
  return found;
}
static void read_device(VkPhysicalDevice device,VkPropertiesFn properties,VkMemoryFn memory,
                        VkExtensionsFn extensions,GpuCards *out) {
  VkPciProperties pci={.type=VkPciPropertiesType};
  VkDriverProperties driver={.type=VkDriverPropertiesType};
  VkIdProperties id={.type=VkIdPropertiesType,.next=&driver};
  VkProperties p={.type=VkProperties2Type,.next=&id};
  bool slot=has_pci_info(extensions,device);
  if (slot) driver.next=&pci;
  properties(device,&p);
#ifdef _WIN32
  // The compatibility pack wraps a card that DXGI and its own driver already list.
  if (driver.id==VkDriverDozen) return;
#endif
  GpuCard *c=&out->card[out->count++];
  *c=(GpuCard){.vendor=p.vendor,.device=p.device};
  snprintf(c->name,sizeof c->name,"%.255s",p.name);
  snprintf(c->driver,sizeof c->driver,"%.255s",driver.info);
  c->kind=p.kind==2 ? GpuDiscrete : p.kind==1 ? GpuIntegrated : p.kind==3 ? GpuVirtual :
          p.kind==4 ? GpuSoftware : GpuOther;
  if (slot && (pci.bus || pci.device)) {
    c->has_pci=true;
    memcpy(c->pci,(uint32_t[]){pci.domain,pci.bus,pci.device,pci.function},sizeof c->pci);
  }
  if (id.luid_valid) { c->has_luid=true; memcpy(c->luid,id.luid,sizeof c->luid); }
  for (unsigned i=0;i<sizeof id.device;i++) c->has_uuid|=id.device[i]!=0;
  memcpy(c->uuid,id.device,sizeof c->uuid);
  VkMemory m={0};
  if (memory) memory(device,&m);
  for (uint32_t i=0;i<m.heap_count && i<16;i++)
    if ((m.heaps[i].flags&1) && m.heaps[i].size>c->memory) c->memory=m.heaps[i].size;
}
// In the loader's order, which is also wgpu's: both ask for the same API version.
static void vulkan_cards(GpuCards *out) {
  out->count=0;
  VkProcFn proc=loader();
  if (!proc || !proc(NULL,"vkEnumerateInstanceVersion")) return;
  VkCreateFn create=(VkCreateFn)proc(NULL,"vkCreateInstance");
  const VkApplication app={.type=VkApplicationInfoType,.app="bloodshot",.api=(1u<<22)|(3u<<12)};
  const VkInstanceInfo info={.type=VkInstanceCreateInfoType,.app=&app};
  VkInstance instance=NULL;
  if (!create || create(&info,NULL,&instance) || !instance) return;
  VkDevicesFn devices=(VkDevicesFn)proc(instance,"vkEnumeratePhysicalDevices");
  VkPropertiesFn properties=(VkPropertiesFn)proc(instance,"vkGetPhysicalDeviceProperties2");
  VkMemoryFn memory=(VkMemoryFn)proc(instance,"vkGetPhysicalDeviceMemoryProperties");
  VkExtensionsFn extensions=(VkExtensionsFn)proc(instance,"vkEnumerateDeviceExtensionProperties");
  VkDestroyFn destroy=(VkDestroyFn)proc(instance,"vkDestroyInstance");
  VkPhysicalDevice all[GpuCardMax];
  uint32_t n=GpuCardMax;
  if (devices && properties && devices(instance,&n,all)>=0)
    for (uint32_t i=0;i<n;i++) read_device(all[i],properties,memory,extensions,out);
  if (destroy) destroy(instance,NULL);
}

static bool same(const GpuCard *a,const GpuCard *b) {
  if (a->has_luid && b->has_luid && !memcmp(a->luid,b->luid,sizeof a->luid)) return true;
  return a->has_pci && b->has_pci && !memcmp(a->pci,b->pci,sizeof a->pci);
}
static bool twins(const GpuCard *a,const GpuCard *b) {
  return a->vendor==b->vendor && a->device==b->device && !strcmp(a->name,b->name);
}
static GpuCards native,dxgi,cards; // every entry of each API, then each card once
static pthread_once_t once=PTHREAD_ONCE_INIT;
static void merge(const GpuCards *from) {
  for (unsigned i=0;i<from->count;i++) {
    const GpuCard *e=&from->card[i];
    if (e->kind==GpuSoftware) continue;
    GpuCard *known=NULL;
    for (unsigned j=0;j<cards.count && !known;j++)
      if (same(&cards.card[j],e)) known=&cards.card[j];
    if (!known) {
      if (cards.count<GpuCardMax) cards.card[cards.count++]=*e;
    } else if (!known->has_pci && e->has_pci) {
      known->has_pci=true;
      memcpy(known->pci,e->pci,sizeof known->pci);
    }
  }
}
static bool after(const GpuCard *a,const GpuCard *b) {
  if (a->has_pci!=b->has_pci) return b->has_pci;
  for (int i=0;i<4 && a->has_pci;i++)
    if (a->pci[i]!=b->pci[i]) return a->pci[i]>b->pci[i];
  return false;
}
static void find_cards(void) {
  vulkan_cards(&native);
  merge(&native);
#ifdef _WIN32
  bs_dxgi_cards(&dxgi);
  merge(&dxgi);
#endif
  for (unsigned i=1;i<cards.count;i++)
    for (unsigned j=i;j && after(&cards.card[j-1],&cards.card[j]);j--) {
      GpuCard swap=cards.card[j];
      cards.card[j]=cards.card[j-1];
      cards.card[j-1]=swap;
    }
}

static void slot_text(const GpuCard *c,char *out,size_t cap) {
  if (!c->has_pci) snprintf(out,cap,"no PCI address");
  else snprintf(out,cap,"%04X:%02X:%02X.%X",c->pci[0],c->pci[1],c->pci[2],c->pci[3]);
}
static void append(char *out,size_t cap,const char *format,...) {
  size_t n=strlen(out);
  va_list args;
  va_start(args,format);
  vsnprintf(out+n,cap-n,format,args);
  va_end(args);
}
static bool holds(const char *text,const char *part) {
  for (;*text;text++) {
    size_t i=0;
    while (part[i] && tolower((unsigned char)text[i])==tolower((unsigned char)part[i])) i++;
    if (!part[i]) return true;
  }
  return false;
}
static const char *asked(void) {
  const char *text=getenv("BLOODSHOT_GPU");
  return text && *text ? text : NULL;
}
bool bs_gpu_asked(void) { return asked()!=NULL; }
static bool refuse(char *err,size_t cap,const char *text,const char *reason,const bool *show) {
  snprintf(err,cap,"BLOODSHOT_GPU=%.64s %s:",text,reason);
  for (unsigned i=0;i<cards.count;i++) {
    if (show && !show[i]) continue;
    char slot[32];
    slot_text(&cards.card[i],slot,sizeof slot);
    append(err,cap,"%s %u = %.80s (%s)",strchr(err,'=')==strrchr(err,'=') ? "" : ",",i,cards.card[i].name,slot);
  }
  return false;
}
// An index, or part of a name or PCI address that only one card has.
static bool choose(const GpuCard **card,char *err,size_t cap) {
  pthread_once(&once,find_cards);
  const char *text=asked(),*part=text;
  if (!cards.count) {
    snprintf(err,cap,"BLOODSHOT_GPU=%.64s, but this PC has no graphics card with a driver",text);
    return false;
  }
  if (strspn(text,"0123456789")==strlen(text)) {
    unsigned long i=strtoul(text,NULL,10);
    if (strlen(text)>4 || i>=cards.count) return refuse(err,cap,text,"is not a card of this PC, which has",NULL);
    *card=&cards.card[i];
    return true;
  }
  // nvidia-smi writes the PCI domain with eight digits.
  if (!strncmp(part,"0000",4) && strcspn(part,":")==8) part+=4;
  bool match[GpuCardMax]={0};
  unsigned hits=0;
  for (unsigned i=0;i<cards.count;i++) {
    char slot[32];
    slot_text(&cards.card[i],slot,sizeof slot);
    match[i]=holds(cards.card[i].name,part) || (cards.card[i].has_pci && holds(slot,part));
    if (match[i]) { hits++; *card=&cards.card[i]; }
  }
  if (!hits) return refuse(err,cap,text,"is not a card of this PC, which has",NULL);
  if (hits>1) return refuse(err,cap,text,"fits several cards, use an index",match);
  return true;
}

static void set_environment(const char *name,const char *value) {
#ifdef _WIN32
  _putenv_s(name,value);
#else
  setenv(name,value,1);
#endif
}
bool bs_gpu_ready(char *err,size_t cap) {
  if (!asked()) return true;
  const GpuCard *c=NULL;
  if (!choose(&c,err,cap)) return false;
  if (c->vendor==0x10DE && c->has_uuid) {
    // CUDA numbers cards its own way. The UUID is the same in Vulkan, CUDA and nvidia-smi.
    char id[64]="GPU-";
    for (int i=0;i<16;i++)
      append(id,sizeof id,"%s%02x",i==4 || i==6 || i==8 || i==10 ? "-" : "",c->uuid[i]);
    const char *now=getenv("CUDA_VISIBLE_DEVICES");
    if (!now || strcmp(now,id)) set_environment("CUDA_VISIBLE_DEVICES",id);
  }
  return true;
}
static bool is_card(WGPUAdapter adapter,const GpuCard *card) {
  WGPUAdapterInfo info=WGPU_ADAPTER_INFO_INIT;
  if (wgpuAdapterGetInfo(adapter,&info)!=WGPUStatus_Success) return false;
  size_t n=!info.device.data ? 0 : info.device.length==WGPU_STRLEN ? strlen(info.device.data) : info.device.length;
  bool ok=info.vendorID==card->vendor && info.deviceID==card->device && n==strlen(card->name) &&
          !memcmp(info.device.data,card->name,n);
  wgpuAdapterInfoFreeMembers(info);
  return ok;
}
WGPUAdapter bs_gpu_adapter(WGPUInstance instance,WGPUBackendType backend,char *err,size_t cap) {
  const GpuCard *card=NULL;
  if (!choose(&card,err,cap)) return NULL;
  const bool d3d=backend==WGPUBackendType_D3D12;
  const GpuCards *list=d3d ? &dxgi : &native;
  const GpuCard *entry=NULL;
  unsigned rank=0,total=0;
  for (unsigned i=0;i<list->count && !entry;i++) if (same(&list->card[i],card)) entry=&list->card[i];
  char slot[32];
  slot_text(card,slot,sizeof slot);
  if (!entry) {
    snprintf(err,cap,"%.80s (%s) has no %s driver",card->name,slot,d3d ? "D3D12" : "Vulkan");
    return NULL;
  }
  for (const GpuCard *e=list->card;e<list->card+list->count;e++)
    if (twins(e,entry)) { rank+=e<entry; total++; }
  const WGPUInstanceEnumerateAdapterOptions options={
    .backends=d3d ? WGPUInstanceBackend_DX12 : WGPUInstanceBackend_Vulkan};
  size_t n=wgpuInstanceEnumerateAdapters(instance,&options,NULL);
  WGPUAdapter *all=n ? calloc(n,sizeof(WGPUAdapter)) : NULL,found=NULL;
  if (all) n=wgpuInstanceEnumerateAdapters(instance,&options,all);
  unsigned seen=0;
  for (size_t i=0;all && i<n;i++) {
    if (is_card(all[i],entry) && seen++==rank) found=all[i];
    else wgpuAdapterRelease(all[i]);
  }
  free(all);
  if (found && seen!=total) { // the lists disagree, so a twin could be the wrong one
    wgpuAdapterRelease(found);
    found=NULL;
  }
  if (!found) {
    snprintf(err,cap,"wgpu cannot open %.80s (%s): it lists %u of %u such adapters",card->name,slot,seen,total);
    return NULL;
  }
  if (getenv("BLOODSHOT_GPU_INFO"))
    fprintf(stderr,"compute: BLOODSHOT_GPU=%.64s is card %d, %s (%s)\n",asked(),(int)(card-cards.card),card->name,slot);
  return found;
}

// The card wgpu takes on its own: the first of the best kind.
static const GpuCard *usual(void) {
  const char *backend=getenv("BLOODSHOT_WGPU_BACKEND");
  bool d3d=backend && (backend[0]=='d' || backend[0]=='D');
  const GpuCards *list=(d3d || !native.count) && dxgi.count ? &dxgi : &native;
  const GpuCard *best=NULL;
  for (unsigned i=0;i<list->count;i++)
    if (!best || list->card[i].kind>best->kind) best=&list->card[i];
  return best;
}
bool bs_gpu_current(GpuCard *out,char *err,size_t cap) {
  pthread_once(&once,find_cards);
  const GpuCard *c=NULL,*first=NULL;
  if (asked()) {
    if (!choose(&c,err,cap)) return false;
  } else if ((first=usual()))
    // The merged entry can know the PCI address that one API alone doesn't.
    for (unsigned i=0;i<cards.count && !c;i++) if (same(first,&cards.card[i])) c=&cards.card[i];
  if (!c) {
    snprintf(err,cap,"no graphics card with a driver");
    return false;
  }
  *out=*c;
  return true;
}
// One card per call: numbers = memory in bytes, 1 for the default card, 1 for the asked card;
// text = name, PCI address, driver and UUID, one per line. Returns how many cards there are.
uint64_t bloodshot_gpu_card(uint32_t index,uint64_t *numbers,uint64_t n,uint8_t *text,uint64_t cap) {
  pthread_once(&once,find_cards);
  if (index>=cards.count || n<3 || !cap) return cards.count;
  const GpuCard *c=&cards.card[index],*first=usual(),*mine=NULL;
  char err[1024],uuid[33]="";
  numbers[0]=c->memory;
  numbers[1]=first && same(first,c);
  numbers[2]=asked() && choose(&mine,err,sizeof err) && mine==c;
  for (int i=0;i<16 && c->has_uuid;i++) append(uuid,sizeof uuid,"%02x",c->uuid[i]);
  char slot[32]="";
  if (c->has_pci) slot_text(c,slot,sizeof slot);
  snprintf((char *)text,cap,"%s\n%s\n%s\n%s",c->name,slot,c->driver,uuid);
  return cards.count;
}
// Checks BLOODSHOT_GPU before any work. Returns 0, or the length of the message.
uint64_t bloodshot_gpu_check(uint8_t *error,uint64_t cap) {
  char err[1024]="";
  if (bs_gpu_ready(err,sizeof err)) return 0;
  size_t n=strlen(err);
  if (n>cap) n=cap;
  if (error) memcpy(error,err,n);
  return n ? n : 1;
}
