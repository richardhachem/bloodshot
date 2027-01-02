// The plate's side of Open Image Denoise: packs light, albedo and normals, runs the filters and
// unpacks. BLOODSHOT_DENOISE_AUX and _QUALITY mean what they do in src/mac/pathtrace_oidn_mac.m,
// and the buffers go through host memory as in pull request 54.
#include "oidn.h"
#include "../oidn_lib.h"
#include "../rows.h"
#include "../stages.h"
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

typedef enum { AuxPrefilter, AuxClean, AuxNoisy } Aux;
enum { Color, Albedo, Normal, Planes };
static const char *const plane_name[Planes]={"color","albedo","normal"};
// Behind the library's lock, like its device.
static struct {
  OidnDevice device;
  OidnFilter beauty,guide[Planes];
  OidnBuffer host[Planes],card[Planes]; // page-locked memory to copy through, NULL on the CPU
  unsigned width,height;
  int quality;
  Aux aux;
} plan;
static _Thread_local char message[1024];

static const char *explain(const char *format,...) {
  int n=snprintf(message,sizeof message,"BLOODSHOT_DENOISE=%s: ",getenv("BLOODSHOT_DENOISE"));
  va_list args;
  va_start(args,format);
  vsnprintf(message+n,sizeof message-(size_t)n,format,args);
  va_end(args);
  return message;
}
const char *pt_oidn_begin(OidnMode *mode) {
  const char *text=getenv("BLOODSHOT_DENOISE");
  *mode=!text ? OidnOff : !strcmp(text,"oidn") ? OidnAsked : !strcmp(text,"auto") ? OidnAuto : OidnOff;
  if (!*mode) return NULL;
  char err[768]="";
  Oidn *o;
  static bool absent; // auto looks once
  bs_oidn_lock();
  bool ok=!(absent && *mode==OidnAuto) && bs_oidn_open(&o,err,sizeof err);
  if (!ok && *mode==OidnAuto && !absent) {
    absent=true;
    fprintf(stderr,"denoise: no Open Image Denoise (%s); using the built-in filter\n",err);
  }
  bs_oidn_unlock();
  if (ok) return NULL;
  if (*mode==OidnAsked) return explain("%s",err);
  *mode=OidnOff;
  return NULL;
}

// Auto is always prefilter here: these guides are means over the lens, the shutter and the pixel, and
// taken as clean their grain shows on every blurred edge and fine texture.
static Aux aux_mode(void) {
  const char *text=getenv("BLOODSHOT_DENOISE_AUX");
  if (!text || !*text || !strcmp(text,"auto")) return AuxPrefilter;
  return !strcmp(text,"prefilter") ? AuxPrefilter : !strcmp(text,"noisy") ? AuxNoisy : AuxClean;
}
static int quality_mode(void) {
  const char *text=getenv("BLOODSHOT_DENOISE_QUALITY");
  return text && !strcmp(text,"fast") ? OidnFast : text && !strcmp(text,"balanced") ? OidnBalanced : OidnHigh;
}
bool pt_oidn_groups(void) {
  const char *text=getenv("BLOODSHOT_DENOISE_GROUPS");
  return text && !strcmp(text,"1");
}
static void clear(const Oidn *o) {
  if (plan.beauty) o->api.release_filter(plan.beauty);
  for (unsigned i=0;i<Planes;i++) {
    if (plan.guide[i]) o->api.release_filter(plan.guide[i]);
    if (plan.host[i]) o->api.release_buffer(plan.host[i]);
    if (plan.card[i]) o->api.release_buffer(plan.card[i]);
  }
  memset(&plan,0,sizeof plan);
}
static OidnFilter filter(const Oidn *o,int quality) {
  OidnFilter f=o->api.new_filter(o->device,"RT");
  if (f) o->api.set_int(f,"quality",quality);
  return f;
}
static void image(const Oidn *o,OidnFilter f,const char *name,unsigned plane) {
  OidnBuffer b=plan.card[plane] ? plan.card[plane] : plan.host[plane];
  o->api.set_image(f,name,b,OidnFloat3,plan.width,plan.height,0,0,0);
}
// Filters and buffers for this size and these settings; the same ones again on the next frame.
static bool prepare(const Oidn *o,unsigned width,unsigned height,Aux aux,char *err,size_t cap) {
  int quality=quality_mode();
  if (plan.device==o->device && plan.beauty && plan.width==width && plan.height==height &&
      plan.quality==quality && plan.aux==aux) return true;
  clear(o);
  plan.device=o->device; plan.width=width; plan.height=height;
  size_t bytes=(size_t)width*height*3*sizeof(float);
  for (unsigned i=0;i<Planes;i++) {
    plan.host[i]=o->api.new_buffer(o->device,bytes,OidnOnHost);
    if (o->type!=OidnCpu) plan.card[i]=o->api.new_buffer(o->device,bytes,OidnOnDevice);
    if (!bs_oidn_ok("allocating the images",err,cap)) return false;
  }
  OidnFilter f=filter(o,quality);
  if (!f) return bs_oidn_ok("making the filter",err,cap);
  plan.beauty=f;
  o->api.set_bool(f,"hdr",true);
  o->api.set_bool(f,"cleanAux",aux!=AuxNoisy);
  for (unsigned i=0;i<Planes;i++) image(o,f,plane_name[i],i);
  image(o,f,"output",Color);
  o->api.commit_filter(f);
  // The guides need less care than the picture: one quality lower, as on macOS.
  for (unsigned i=Albedo;aux==AuxPrefilter && i<Planes;i++) {
    f=plan.guide[i]=filter(o,quality>OidnFast ? quality-1 : OidnFast);
    if (!f) break;
    image(o,f,plane_name[i],i);
    image(o,f,"output",i);
    o->api.commit_filter(f);
  }
  plan.quality=quality; plan.aux=aux;
  return bs_oidn_ok("making the filters",err,cap);
}

typedef struct {
  const Exposure *e;
  float *plane[Planes];
  unsigned group;
  atomic_bool lit; // the group has light somewhere
} Copy;
static void put(float *to,V v,float least,float most) {
  for (int k=0;k<3;k++) to[k]=isfinite(v[k]) ? bound(v[k],least,most) : 0;
}
static void pack(void *ptr,unsigned y) {
  const Copy *c=ptr;
  const Exposure *e=c->e;
  size_t at=(size_t)(e->roi_y+y)*e->width+e->roi_x,to=3*(size_t)y*e->roi_w;
  for (unsigned x=0;x<e->roi_w;x++,at++,to+=3) {
    const Guide *g=e->guide+at;
    V light=e->output[at].xyz;
    if (e->has_glossy) light+=e->glossy[at].xyz;
    put(c->plane[Color]+to,light,0,65000);
    // An empty background has albedo 1 and no normal, so an edge pixel is a true mean of its samples.
    put(c->plane[Albedo]+to,g->tint,0,1);
    put(c->plane[Normal]+to,g->normal,-1,1);
  }
}
// The film's alpha stays what the samples measured. Where it lets light through, the light stays too:
// the two are noisy together, and clean light over a noisy alpha looks worse than neither cleaned.
static void unpack(void *ptr,unsigned y) {
  const Copy *c=ptr;
  const Exposure *e=c->e;
  size_t at=(size_t)(e->roi_y+y)*e->width+e->roi_x,from=3*(size_t)y*e->roi_w;
  for (unsigned x=0;x<e->roi_w;x++,at++,from+=3) {
    V4 out=e->output[at];
    if (e->has_glossy) out+=e->glossy[at];
    if (!e->film || !(e->film[at].clear>0)) put((float *)&out,load3(c->plane[Color]+from),0,65000);
    e->output[at]=out;
  }
}
static void pack_group(void *ptr,unsigned y) {
  Copy *c=ptr;
  const Exposure *e=c->e;
  size_t at=(size_t)(e->roi_y+y)*e->width+e->roi_x,to=3*(size_t)y*e->roi_w;
  bool lit=false;
  for (unsigned x=0;x<e->roi_w;x++,at++,to+=3) {
    V light=e->groups[at].g[c->group];
    lit|=light.x>0 || light.y>0 || light.z>0;
    put(c->plane[Color]+to,light,0,65000);
  }
  if (lit) atomic_store_explicit(&c->lit,true,memory_order_relaxed);
}
static void unpack_group(void *ptr,unsigned y) {
  const Copy *c=ptr;
  const Exposure *e=c->e;
  size_t at=(size_t)(e->roi_y+y)*e->width+e->roi_x,from=3*(size_t)y*e->roi_w;
  for (unsigned x=0;x<e->roi_w;x++,at++,from+=3)
    if (!e->film || !(e->film[at].clear>0))
      put((float *)&e->groups[at].g[c->group],load3(c->plane[Color]+from),0,65000);
}
// Cleaned one by one, the groups add up to a little more or less than the cleaned picture, which had
// more light to go by. They share the difference by the square of their light, as their errors do, and
// none moves by more than a tenth: a faint group would otherwise pay for a bright one.
static void settle(void *ptr,unsigned y) {
  const Copy *c=ptr;
  const Exposure *e=c->e;
  size_t at=(size_t)(e->roi_y+y)*e->width+e->roi_x;
  for (unsigned x=0;x<e->roi_w;x++,at++) {
    if (e->film && e->film[at].clear>0) continue;
    V *g=e->groups[at].g,sum=rgb(0),squares=rgb(0);
    for (unsigned k=0;k<PtLightGroupCount;k++) { sum+=g[k]; squares+=g[k]*g[k]; }
    V rest=e->output[at].xyz-sum;
    for (int i=0;i<3;i++)
      for (unsigned k=0;k<PtLightGroupCount && squares[i]>0;k++)
        g[k][i]*=1+bound(rest[i]*g[k][i]/squares[i],-.1f,.1f);
  }
}
// What is still to clean, so a second try on the CPU doesn't clean anything twice.
typedef struct { bool picture; unsigned groups; } Left;
// After the picture, while the cleaned guides are still in place. The picture's filter serves every
// group: it finds the exposure of each by itself. A black group stays as it is.
static bool run_groups(Oidn *o,Copy *c,Left *left,bool whole,char *err,size_t cap) {
  const Exposure *e=c->e;
  size_t bytes=(size_t)e->roi_w*e->roi_h*3*sizeof(float);
  double t0=bs_clock_ms();
  unsigned count=0;
  for (unsigned k=0;k<PtLightGroupCount;k++) {
    if (!(left->groups>>k&1u)) continue;
    c->group=k;
    atomic_store(&c->lit,false);
    bs_rows(e->roi_h,pack_group,c);
    if (!atomic_load(&c->lit)) continue;
    if (plan.card[Color]) o->api.write_buffer(plan.card[Color],0,bytes,c->plane[Color]);
    o->api.execute(plan.beauty);
    if (plan.card[Color]) o->api.read_buffer(plan.card[Color],0,bytes,c->plane[Color]);
    if (!bs_oidn_ok("cleaning a light group",err,cap)) return false;
    bs_rows(e->roi_h,unpack_group,c);
    left->groups&=~(1u<<k);
    count++;
  }
  if (whole) bs_rows(e->roi_h,settle,c);
  if (getenv("BLOODSHOT_GPU_INFO"))
    fprintf(stderr,"trace: oidn cleaned %u light groups in %.2f ms\n",count,bs_clock_ms()-t0);
  return true;
}
static bool run(Oidn *o,Exposure *e,Aux aux,Left *left,bool whole,char *err,size_t cap) {
  double t0=bs_clock_ms();
  if (!prepare(o,e->roi_w,e->roi_h,aux,err,cap)) return false;
  Copy c={.e=e};
  for (unsigned i=0;i<Planes;i++)
    if (!(c.plane[i]=o->api.buffer_data(plan.host[i]))) return bs_oidn_ok("reading a buffer's address",err,cap);
  double t1=bs_clock_ms();
  bs_rows(e->roi_h,pack,&c);
  double t2=bs_clock_ms();
  size_t bytes=(size_t)e->roi_w*e->roi_h*3*sizeof(float);
  for (unsigned i=0;i<Planes;i++)
    if (plan.card[i]) o->api.write_buffer(plan.card[i],0,bytes,c.plane[i]);
  double t3=bs_clock_ms();
  for (unsigned i=Albedo;i<Planes;i++)
    if (plan.guide[i]) o->api.execute(plan.guide[i]);
  if (left->picture) o->api.execute(plan.beauty);
  double t4=bs_clock_ms();
  if (plan.card[Color]) o->api.read_buffer(plan.card[Color],0,bytes,c.plane[Color]);
  if (!bs_oidn_ok("cleaning the picture",err,cap)) return false;
  double t5=bs_clock_ms();
  if (left->picture) bs_rows(e->roi_h,unpack,&c);
  left->picture=false;
  double t6=bs_clock_ms();
  if (getenv("BLOODSHOT_GPU_INFO"))
    fprintf(stderr,"trace: oidn %ux%u %.2f ms (oidn_init_ms=%.2f, pack=%.2f, upload=%.2f, oidn_exec_ms=%.2f, "
            "download=%.2f, unpack=%.2f, aux=%s, quality=%s) on %s\n",e->roi_w,e->roi_h,t6-t0,t1-t0,t2-t1,t3-t2,
            t4-t3,t5-t4,t6-t5,aux==AuxClean ? "clean" : aux==AuxNoisy ? "noisy" : "prefilter",
            plan.quality==OidnFast ? "fast" : plan.quality==OidnBalanced ? "balanced" : "high",o->name);
  return !left->groups || run_groups(o,&c,left,whole,err,cap);
}
const char *pt_oidn(Exposure *e,OidnMode *mode,unsigned groups) {
  char err[768]="",why[768];
  Oidn *o;
  Aux aux=aux_mode();
  Left left={true,groups};
  // Caustics are in the picture but in no group, so with them the two can't be made to agree.
  bool whole=groups==0xffu && !(e->world->c[BS_CAM_PHOTONS] && e->world->glass);
  bs_oidn_lock();
  bool ok=bs_oidn_open(&o,err,sizeof err) && run(o,e,aux,&left,whole,err,sizeof err);
  if (!ok && o->device) {
    // A full card, most likely.
    memcpy(why,err,sizeof why);
    clear(o);
    ok=bs_oidn_to_cpu(why,err,sizeof err) && run(o,e,aux,&left,whole,err,sizeof err);
  }
  bs_oidn_unlock();
  if (ok) return NULL;
  if (*mode==OidnAsked) return explain("%s",err);
  if (!left.picture) {
    fprintf(stderr,"denoise: Open Image Denoise failed (%s); light groups stay as traced\n",err);
    return NULL;
  }
  fprintf(stderr,"denoise: Open Image Denoise failed (%s); using the built-in filter\n",err);
  *mode=OidnOff;
  return NULL;
}
