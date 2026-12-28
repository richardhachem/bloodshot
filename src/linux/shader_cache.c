// One file for each set of pipelines, named after everything that shapes it: the source
// with its flags, the entry points, the GPU, its driver and wgpu-native. A new engine or
// driver therefore looks for other names, and the old files age out.
#include "shader_cache.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef WGPU_NATIVE_PIPELINE_CACHE
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>
#endif

enum { PathMax=1024, FileMax=64<<20, FolderMax=256<<20, PatienceMs=300000 };
static const char suffix[]=".pipeline";
typedef struct { char magic[8]; uint64_t key,size,sum; } Header;
static const char magic[8]="BSPIPE1";

static uint64_t fnv(uint64_t h,const void *data,size_t n) {
  const unsigned char *p=data;
  for (size_t i=0;i<n;i++) h=(h^p[i])*1099511628211ull;
  return h;
}
static const uint64_t Start=14695981039346656037ull;

#ifdef _WIN32
static long process(void) { return (long)GetCurrentProcessId(); }
static bool folder_made(const char *path) {
  return CreateDirectoryA(path,NULL) || GetLastError()==ERROR_ALREADY_EXISTS;
}
static bool replace(const char *from,const char *to) { return MoveFileExA(from,to,MOVEFILE_REPLACE_EXISTING); }
static void touch(const char *path) {
  HANDLE f=CreateFileA(path,FILE_WRITE_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,0,NULL);
  if (f==INVALID_HANDLE_VALUE) return;
  FILETIME now;
  GetSystemTimeAsFileTime(&now);
  SetFileTime(f,NULL,NULL,&now);
  CloseHandle(f);
}
#else
static long process(void) { return (long)getpid(); }
static bool folder_made(const char *path) { return !mkdir(path,0755) || errno==EEXIST; }
static bool replace(const char *from,const char *to) { return !rename(from,to); }
static void touch(const char *path) { utime(path,NULL); }
#endif
static bool ours(const char *name) {
  size_t n=strlen(name),m=sizeof suffix-1;
  return n>m && !strcmp(name+n-m,suffix);
}
// Total size of the files here, and the one used longest ago.
static uint64_t survey(const char *dir,char oldest[PathMax]) {
  uint64_t total=0,least=UINT64_MAX;
  *oldest=0;
#ifdef _WIN32
  char glob[PathMax];
  WIN32_FIND_DATAA f;
  if (snprintf(glob,sizeof glob,"%s/*%s",dir,suffix)>=(int)sizeof glob) return 0;
  HANDLE h=FindFirstFileA(glob,&f);
  if (h==INVALID_HANDLE_VALUE) return 0;
  do {
    if (!ours(f.cFileName) || (f.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)) continue;
    uint64_t size=(uint64_t)f.nFileSizeHigh<<32|f.nFileSizeLow;
    uint64_t when=(uint64_t)f.ftLastWriteTime.dwHighDateTime<<32|f.ftLastWriteTime.dwLowDateTime;
    const char *name=f.cFileName;
#else
  DIR *h=opendir(dir);
  if (!h) return 0;
  for (struct dirent *f;(f=readdir(h));) {
    char path[PathMax];
    struct stat st;
    if (!ours(f->d_name) || snprintf(path,sizeof path,"%s/%s",dir,f->d_name)>=(int)sizeof path ||
        lstat(path,&st) || !S_ISREG(st.st_mode)) continue;
    uint64_t size=(uint64_t)st.st_size,when=(uint64_t)st.st_mtime;
    const char *name=f->d_name;
#endif
    total+=size;
    if (when<least && snprintf(oldest,PathMax,"%s/%s",dir,name)<PathMax) least=when;
#ifdef _WIN32
  } while (FindNextFileA(h,&f));
  FindClose(h);
#else
  }
  closedir(h);
#endif
  return total;
}
static bool folder(char dir[PathMax]) {
  static const struct { const char *name,*below; } roots[]={
    {"BLOODSHOT_VULKAN_CACHE",""},{"XDG_CACHE_HOME","/bloodshot/vulkan"},
#ifdef _WIN32
    {"LOCALAPPDATA","/bloodshot/vulkan"},
#endif
    {"HOME","/.cache/bloodshot/vulkan"}};
  for (unsigned j=0;j<sizeof roots/sizeof roots[0];j++) {
    const char *root=getenv(roots[j].name);
    if (!root || !*root) continue;
    int n=snprintf(dir,PathMax,"%s%s",root,roots[j].below);
    if (n<=0 || n>=PathMax) return false;
    for (char *p=dir+1;*p;p++) {
      if (*p!='/' && *p!='\\') continue;
      char c=*p;
      *p=0;
      (void)folder_made(dir); // A drive or a share name fails here, and need not be made.
      *p=c;
    }
    return folder_made(dir);
  }
  return false;
}
static bool file(char path[PathMax],const char *dir,uint64_t key,const char *part) {
  int n=snprintf(path,PathMax,"%s/%016llx%s%s",dir,(unsigned long long)key,part,suffix);
  return n>0 && n<PathMax;
}
static void load(ShaderCache *c) {
  char dir[PathMax],path[PathMax];
  if (!folder(dir) || !file(path,dir,c->key,"")) return;
  FILE *f=fopen(path,"rb");
  if (!f) return;
  Header h;
  void *bytes=NULL;
  bool ok=fread(&h,sizeof h,1,f)==1 && !memcmp(h.magic,magic,sizeof magic) && h.key==c->key &&
          h.size && h.size<=FileMax && (bytes=malloc(h.size)) && fread(bytes,h.size,1,f)==1 &&
          fgetc(f)==EOF && fnv(Start,bytes,h.size)==h.sum;
  fclose(f);
  if (!ok) { free(bytes); return; }
  c->bytes=bytes; c->size=h.size;
  touch(path);
}
// A whole file or none: another process may read or write the same one.
static void save(uint64_t key,const void *bytes,size_t size) {
  static atomic_uint turn;
  char dir[PathMax],path[PathMax],draft[PathMax],part[48];
  snprintf(part,sizeof part,".%ld.%u",process(),atomic_fetch_add(&turn,1));
  if (!folder(dir) || !file(path,dir,key,"") || !file(draft,dir,key,part)) return;
  FILE *f=fopen(draft,"wb");
  if (!f) return;
  Header h={.key=key,.size=size,.sum=fnv(Start,bytes,size)};
  memcpy(h.magic,magic,sizeof magic);
  bool ok=fwrite(&h,sizeof h,1,f)==1 && fwrite(bytes,size,1,f)==1;
  ok=!fclose(f) && ok;
  if (!ok || !replace(draft,path)) remove(draft);
  char oldest[PathMax];
  while (survey(dir,oldest)>FolderMax && *oldest && !remove(oldest)) {}
}
static const WGPUFeatureName Feature=(WGPUFeatureName)WGPUNativeFeature_PipelineCache;
bool bs_shader_cache_wanted(WGPUAdapter adapter) {
  const char *off=getenv("BLOODSHOT_NO_CACHE");
  return (!off || !*off || !strcmp(off,"0")) && wgpuAdapterHasFeature(adapter,Feature);
}
// Two processes that miss the same file at once: one compiles, the other waits for its
// result. The system frees the turn of a process that dies, and patience is limited.
// Returns 0 when there is nothing to wait with. `waited` says that someone else had it.
#ifdef _WIN32
static intptr_t take_turn(uint64_t key,bool *waited) {
  char name[64];
  snprintf(name,sizeof name,"Global\\bloodshot-%016llx",(unsigned long long)key);
  HANDLE h=CreateMutexA(NULL,FALSE,name);
  if (!h) return 0;
  DWORD got=WaitForSingleObject(h,0);
  if (got==WAIT_TIMEOUT) { *waited=true; got=WaitForSingleObject(h,PatienceMs); }
  if (got==WAIT_OBJECT_0 || got==WAIT_ABANDONED) return (intptr_t)h;
  CloseHandle(h);
  return 0;
}
static void end_turn(uint64_t,intptr_t turn) {
  if (!turn) return;
  ReleaseMutex((HANDLE)turn);
  CloseHandle((HANDLE)turn);
}
#else
static bool turn_path(char path[PathMax],uint64_t key) {
  char dir[PathMax];
  if (!folder(dir)) return false;
  int n=snprintf(path,PathMax,"%s/%016llx.turn",dir,(unsigned long long)key);
  return n>0 && n<PathMax;
}
static intptr_t take_turn(uint64_t key,bool *waited) {
  char path[PathMax];
  int fd=turn_path(path,key) ? open(path,O_CREAT|O_RDWR|O_CLOEXEC,0644) : -1;
  if (fd<0) return 0;
  for (int ms=0;ms<PatienceMs;ms+=100) {
    if (!flock(fd,LOCK_EX|LOCK_NB)) return fd+1;
    if (errno!=EWOULDBLOCK && errno!=EINTR) break;
    *waited=true;
    nanosleep(&(struct timespec){.tv_nsec=100000000},NULL);
  }
  close(fd);
  return 0;
}
static void end_turn(uint64_t key,intptr_t turn) {
  char path[PathMax];
  if (!turn) return;
  if (turn_path(path,key)) unlink(path);
  close((int)turn-1);
}
#endif
ShaderCache bs_shader_cache_open(Compute *g,const char *source,const char *const *entries,unsigned count) {
  ShaderCache c={0};
  if (!wgpuDeviceHasFeature(g->device,Feature)) return c;
  uint32_t version=wgpuGetVersion();
  c.key=fnv(fnv(Start,g->adapter,strlen(g->adapter)+1),&version,sizeof version);
  c.key=fnv(c.key,source,strlen(source)+1);
  for (unsigned j=0;j<count;j++) c.key=fnv(c.key,entries[j],strlen(entries[j])+1);
  load(&c);
  if (!c.bytes) {
    bool waited=false;
    c.turn=take_turn(c.key,&waited);
    load(&c); // Its last owner may just have finished.
    if (c.bytes || waited) {
      // With or without the file, those that waited go on together from here.
      end_turn(c.key,c.turn);
      c.turn=0;
    }
  }
  // The driver checks the data against itself and starts empty if it does not fit.
  // Its errors stay here: the pipelines can do without a cache.
  bs_push(g);
  c.live=wgpuDeviceCreatePipelineCache(g->device,c.bytes,c.size);
  if (!bs_pop(g)) {
    if (c.live) wgpuPipelineCacheRelease(c.live);
    c.live=NULL;
    g->error[0]=0;
  }
  return c;
}
WGPUComputePipeline bs_shader_cache_pipeline(Compute *g,const ShaderCache *c,const WGPUComputePipelineDescriptor *desc) {
  return wgpuDeviceCreateComputePipelineCached(g->device,desc,c->live);
}
void bs_shader_cache_close(ShaderCache *c,bool compiled) {
  size_t size=c->live && compiled ? wgpuPipelineCacheGetData(c->live,NULL,0) : 0;
  void *bytes=size && size<=FileMax ? malloc(size) : NULL;
  // A complete hit gives back the bytes it got.
  if (bytes && wgpuPipelineCacheGetData(c->live,bytes,size)==size &&
      (size!=c->size || memcmp(bytes,c->bytes,size))) save(c->key,bytes,size);
  free(bytes);
  free(c->bytes);
  if (c->live) wgpuPipelineCacheRelease(c->live);
  end_turn(c->key,c->turn);
  *c=(ShaderCache){0};
}
#else
bool bs_shader_cache_wanted(WGPUAdapter) { return false; }
ShaderCache bs_shader_cache_open(Compute *,const char *,const char *const *,unsigned) { return (ShaderCache){0}; }
WGPUComputePipeline bs_shader_cache_pipeline(Compute *g,const ShaderCache *,const WGPUComputePipelineDescriptor *desc) {
  return wgpuDeviceCreateComputePipeline(g->device,desc);
}
void bs_shader_cache_close(ShaderCache *,bool) {}
#endif
