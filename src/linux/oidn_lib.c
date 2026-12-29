// Finds Open Image Denoise and opens it on the card that traces. See oidn_lib.h. The environment
// variables and the symbol table follow src/mac/pathtrace_oidn_mac.m and pull request 54.
#define _GNU_SOURCE
#include "oidn_lib.h"
#include "gpu_cards.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <wchar.h>
static SRWLOCK mutex=SRWLOCK_INIT;
void bs_oidn_lock(void) { AcquireSRWLockExclusive(&mutex); }
void bs_oidn_unlock(void) { ReleaseSRWLockExclusive(&mutex); }
double bs_oidn_ms(void) {
  LARGE_INTEGER rate,now;
  QueryPerformanceFrequency(&rate);
  QueryPerformanceCounter(&now);
  return 1000.*(double)now.QuadPart/(double)rate.QuadPart;
}
#else
#include <dlfcn.h>
#include <pthread.h>
#include <time.h>
static pthread_mutex_t mutex=PTHREAD_MUTEX_INITIALIZER;
void bs_oidn_lock(void) { pthread_mutex_lock(&mutex); }
void bs_oidn_unlock(void) { pthread_mutex_unlock(&mutex); }
double bs_oidn_ms(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC,&now);
  return 1000.*(double)now.tv_sec+1.e-6*(double)now.tv_nsec;
}
#endif

static Oidn oidn;
static void *library; // never unloaded: CUDA and TBB leave exit handlers behind

#ifdef _WIN32
enum { PathMax=4096 };
// The folder of `path` first, so that the library finds its own parts there.
static void *load(const wchar_t *path) {
  if (GetFileAttributesW(path)==INVALID_FILE_ATTRIBUTES) return NULL;
  return (void *)LoadLibraryExW(path,NULL,LOAD_WITH_ALTERED_SEARCH_PATH);
}
static void *symbol(const char *name) { return (void *)GetProcAddress((HMODULE)library,name); }
static void *find_library(char *err,size_t cap) {
  wchar_t folder[PathMax],path[PathMax+64];
  DWORD n=GetEnvironmentVariableW(L"BLOODSHOT_OIDN_LIB",folder,PathMax);
  if (n && n<PathMax) {
    // An altered search path is only defined for an absolute path.
    DWORD full=GetFullPathNameW(folder,PathMax,path,NULL);
    void *lib=full && full<PathMax ? load(path) : NULL;
    if (!lib) snprintf(err,cap,"failed to load BLOODSHOT_OIDN_LIB='%s' (Windows error %lu)",
                       getenv("BLOODSHOT_OIDN_LIB"),(unsigned long)GetLastError());
    return lib;
  }
  static const wchar_t *const places[]={L"",L"oidn\\"};
  n=GetModuleFileNameW(NULL,folder,PathMax);
  wchar_t *slash=n && n<PathMax ? wcsrchr(folder,L'\\') : NULL;
  if (slash) {
    slash[1]=0;
    for (unsigned i=0;i<sizeof places/sizeof *places;i++) {
      swprintf(path,sizeof path/sizeof *path,L"%ls%lsOpenImageDenoise.dll",folder,places[i]);
      void *lib=load(path);
      if (lib) return lib;
    }
  }
  // Tests and tools run from elsewhere; target/win/env.sh names the checkout.
  n=GetEnvironmentVariableW(L"BLOODSHOT_NATIVE_ROOT",folder,PathMax);
  if (n && n<PathMax) {
    swprintf(path,sizeof path/sizeof *path,L"%ls\\target\\oidn\\OpenImageDenoise.dll",folder);
    void *lib=load(path);
    if (lib) return lib;
  }
  snprintf(err,cap,"could not find OpenImageDenoise.dll beside the program or in target/oidn; "
           "run scripts/windows-setup.ps1 -Oidn or set BLOODSHOT_OIDN_LIB");
  return NULL;
}
#else
static void *symbol(const char *name) { return dlsym(library,name); }
static void *find_library(char *err,size_t cap) {
  const char *asked=getenv("BLOODSHOT_OIDN_LIB");
  if (asked && *asked) {
    void *lib=dlopen(asked,RTLD_NOW|RTLD_LOCAL);
    const char *why=lib ? NULL : dlerror();
    if (!lib) snprintf(err,cap,"failed to load BLOODSHOT_OIDN_LIB='%s': %s",asked,why ? why : "dlopen failed");
    return lib;
  }
  static const char *const places[]={"libOpenImageDenoise.so.2","libOpenImageDenoise.so",
                                     "/usr/local/lib/libOpenImageDenoise.so.2"};
  for (unsigned i=0;i<sizeof places/sizeof *places;i++) {
    void *lib=dlopen(places[i],RTLD_NOW|RTLD_LOCAL);
    if (lib) return lib;
  }
  snprintf(err,cap,"could not find libOpenImageDenoise.so.2; set BLOODSHOT_OIDN_LIB to its path");
  return NULL;
}
#endif

static bool resolve(char *err,size_t cap) {
  OidnApi *a=&oidn.api;
  const struct { void *to; const char *name; } table[]={
    {&a->new_device,"oidnNewDevice"},
    {&a->new_by_uuid,"oidnNewDeviceByUUID"},{&a->new_by_pci,"oidnNewDeviceByPCIAddress"},
    {&a->release_device,"oidnReleaseDevice"},{&a->commit_device,"oidnCommitDevice"},
    {&a->device_error,"oidnGetDeviceError"},{&a->device_int,"oidnGetDeviceInt"},
    {&a->set_device_int,"oidnSetDeviceInt"},{&a->set_device_bool,"oidnSetDeviceBool"},
    {&a->new_buffer,"oidnNewBufferWithStorage"},{&a->release_buffer,"oidnReleaseBuffer"},
    {&a->buffer_data,"oidnGetBufferData"},{&a->write_buffer,"oidnWriteBuffer"},
    {&a->read_buffer,"oidnReadBuffer"},{&a->new_filter,"oidnNewFilter"},
    {&a->release_filter,"oidnReleaseFilter"},{&a->set_image,"oidnSetFilterImage"},
    {&a->set_bool,"oidnSetFilterBool"},{&a->set_int,"oidnSetFilterInt"},
    {&a->commit_filter,"oidnCommitFilter"},{&a->execute,"oidnExecuteFilter"}};
  for (unsigned i=0;i<sizeof table/sizeof *table;i++) {
    void *at=symbol(table[i].name);
    if (!at) {
      snprintf(err,cap,"the library has no %s; version 2.2 or newer is needed",table[i].name);
      return false;
    }
    memcpy(table[i].to,&at,sizeof at);
  }
  return true;
}

bool bs_oidn_ok(const char *what,char *err,size_t cap) {
  const char *text=NULL;
  int code=oidn.api.device_error(oidn.device,&text);
  if (code) snprintf(err,cap,"%s failed (code %d): %s",what,code,text && *text ? text : "unknown error");
  return !code;
}
static bool start(OidnDevice device,int type,const char *name,char *err,size_t cap) {
  oidn.device=device; // NULL reads the error of the attempt itself
  if (!device) {
    if (bs_oidn_ok(name,err,cap)) snprintf(err,cap,"%s: no such device",name);
    return false;
  }
  if (type==OidnCpu) {
    oidn.api.set_device_bool(device,"setAffinity",false);
    const char *text=getenv("BLOODSHOT_OIDN_THREADS");
    int threads=text ? atoi(text) : 0;
    if (threads>0) oidn.api.set_device_int(device,"numThreads",threads);
  }
  oidn.api.commit_device(device);
  if (!bs_oidn_ok(name,err,cap)) {
    oidn.api.release_device(device);
    oidn.device=NULL;
    return false;
  }
  oidn.type=oidn.api.device_int(device,"type");
  snprintf(oidn.name,sizeof oidn.name,"%s",name);
  if (getenv("BLOODSHOT_GPU_INFO")) {
    int version=oidn.api.device_int(device,"version");
    fprintf(stderr,"oidn: %d.%d.%d on %s\n",version/10000,version/100%100,version%100,name);
  }
  return true;
}
static bool start_cpu(char *err,size_t cap) {
  return start(oidn.api.new_device(OidnCpu),OidnCpu,"the CPU",err,cap);
}
// CUDA numbers cards its own way, so go by what Vulkan and CUDA both know of a card.
static bool start_card(char *err,size_t cap) {
  GpuCard card;
  if (!bs_gpu_current(&card,err,cap)) return false;
  char name[300];
  if (card.has_pci) snprintf(name,sizeof name,"%.200s (%04X:%02X:%02X.%X)",card.name,
                             card.pci[0],card.pci[1],card.pci[2],card.pci[3]);
  else snprintf(name,sizeof name,"%.200s",card.name);
  OidnDevice device=card.has_uuid ? oidn.api.new_by_uuid(card.uuid) : !card.has_pci ? NULL :
    oidn.api.new_by_pci((int)card.pci[0],(int)card.pci[1],(int)card.pci[2],(int)card.pci[3]);
  return start(device,OidnCuda,name,err,cap);
}
static bool wants(const char *device) {
  const char *text=getenv("BLOODSHOT_OIDN_DEVICE");
  return text && !strcmp(text,device);
}
bool bs_oidn_to_cpu(const char *why,char *err,size_t cap) {
  if (wants("cuda") || oidn.type==OidnCpu) {
    snprintf(err,cap,"%s",why);
    return false;
  }
  fprintf(stderr,"oidn: the graphics card can't be used (%s); cleaning on the CPU\n",why);
  if (oidn.device) oidn.api.release_device(oidn.device);
  oidn.device=NULL;
  return start_cpu(err,cap);
}
bool bs_oidn_open(Oidn **out,char *err,size_t cap) {
  *out=&oidn;
  if (oidn.device) return true;
  const char *text=getenv("BLOODSHOT_OIDN_DEVICE");
  if (text && *text && !wants("auto") && !wants("cuda") && !wants("cpu")) {
    snprintf(err,cap,"BLOODSHOT_OIDN_DEVICE must be auto, cuda or cpu");
    return false;
  }
  if (!library && !(library=find_library(err,cap))) return false;
  if (!oidn.api.execute && !resolve(err,cap)) { oidn.api.execute=NULL; return false; }
  if (wants("cpu")) return start_cpu(err,cap);
  char why[512]="";
  return start_card(why,sizeof why) || bs_oidn_to_cpu(why,err,cap);
}
