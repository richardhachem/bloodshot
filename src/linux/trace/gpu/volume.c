// Medium3D for volume.wgsl.inc: the records and brick maxima go into the aux
// buffer, and every volume of the scene into one texture, stacked along z.
#include "packet.h"
#include "../medium.h"
#include "../fire/domain.h"
#include "../../../mac/linear_exr.h"

enum { NullWords=2, MediumWords=8 };

static const BsMedium3D *medium_of(const World *w,unsigned j,uint32_t *id) {
  const BsMedium3D *m=pt_medium_of_obj(w,w->objects+j);
  *id=m ? w->objects[j].ext->medium_id : 0;
  return m;
}
// Volumes in the order of first use. The host keeps up to 64.
typedef struct {
  const PtVol3D *vol[BS_VOL3D_MAX_COUNT];
  unsigned layer[BS_VOL3D_MAX_COUNT],bricks[BS_VOL3D_MAX_COUNT];
  unsigned count,width,height,depth,cells,mediums;
  bool half;
} Stack;
static unsigned slot(Stack *s,const PtVol3D *v) {
  for (unsigned k=0;k<s->count;k++) if (s->vol[k]==v) return k;
  unsigned k=s->count++;
  s->vol[k]=v;
  s->layer[k]=s->depth;
  s->bricks[k]=s->cells;
  s->width=v->nx>s->width ? v->nx : s->width;
  s->height=v->ny>s->height ? v->ny : s->height;
  s->depth+=v->nz;
  s->cells+=v->bx*v->by*v->bz;
  s->half|=v->f16;
  return k;
}
static Stack stack(const World *w) {
  Stack s={0};
  uint32_t id;
  for (unsigned j=0;j<w->count;j++) {
    const BsMedium3D *m=medium_of(w,j,&id);
    if (!m) continue;
    (void)slot(&s,w->maps->vols+m->vol_slot);
    if (id>s.mediums) s.mediums=id;
  }
  return s;
}
const char *pt_media_refusal(const World *w) {
  if (!w->mediums) return NULL;
  if (w->fire) return "Scene3D Medium3D next to a plume is unsupported on wgpu";
  if (w->med_tlas_nulls)
    return "Scene3D Medium3D in open air is unsupported on wgpu unless it fills plain boxes (8 at most) without panes, mist or Air3D";
  Stack s=stack(w);
  // The limit of every adapter; offsets travel as floats.
  if (s.width>2048 || s.height>2048 || s.depth>2048 || s.cells>1u<<24)
    return "Scene3D Medium3D volumes exceed a wgpu 3D texture";
  return NULL;
}
size_t pt_media_words(const World *w,Batch *batch) {
  Stack s=stack(w);
  batch->clusters=w->med_analytic ? w->null_vol_count : 0;
  return (size_t)NullWords*batch->clusters+(size_t)MediumWords*s.mediums+s.cells;
}
static void records(const World *w,Stack *s,unsigned nulls,V4 *out) {
  for (unsigned k=0;k<nulls;k++) {
    out[2*k]=v4(w->null_vols[k].bmin,w->null_vols[k].inst);
    out[2*k+1]=v4(w->null_vols[k].bmax,0);
  }
  V4 *table=out+NullWords*nulls;
  size_t head=NullWords*nulls+(size_t)MediumWords*s->mediums;
  for (unsigned j=0;j<w->count;j++) {
    uint32_t id;
    const BsMedium3D *m=medium_of(w,j,&id);
    if (!m) continue;
    const PtVol3D *v=w->maps->vols+m->vol_slot;
    unsigned k=slot(s,v);
    float back=(float)((m->flags>>BS_MEDIUM_BACK_G_SHIFT)&255u)/255.f;
    float share=(float)((m->flags>>BS_MEDIUM_BACK_WEIGHT_SHIFT)&255u)/255.f;
    V4 *r=table+MediumWords*(id-1);
    r[0]=v4(load3(m->center),m->sigma_s_scale);
    r[1]=v4(load3(m->half_extent),m->majorant);
    r[2]=v4(load3(m->sigma_a_base),m->emit_scale);
    r[3]=v4(load3(m->sigma_a_scale),bound(m->phase_g,-.99f,.99f));
    r[4]=v4(load3(m->emit_color),lo(back,.99f));
    r[5]=(V4){v->nx,v->ny,v->nz,share};
    r[6]=(V4){s->layer[k],head+s->bricks[k],m->max_steps,m->max_scatters};
    r[7]=(V4){(m->flags&BS_MEDIUM_LIT)!=0u,m->skin_frost,0,0};
  }
  for (unsigned k=0;k<s->count;k++) {
    const PtVol3D *v=s->vol[k];
    memcpy(out+head+s->bricks[k],v->bounds,(size_t)v->bx*v->by*v->bz*sizeof(V4));
  }
}
// Texels go up as they are. Only a scene that mixes both formats converts.
static bool upload(Compute *g,const Volume *t,const PtVol3D *v,unsigned layer,bool half) {
  bool widen=half && !v->f16;
  size_t texel=half ? 8 : 4,plane=(size_t)v->nx*v->ny;
  unsigned slab=(32u<<20)/(plane*texel);
  if (!slab) slab=1;
  uint16_t *wide=widen ? malloc((size_t)slab*plane*texel) : NULL;
  if (widen && !wide) return false;
  WGPUTexelCopyTextureInfo target=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
  target.texture=t->texture;
  WGPUTexelCopyBufferLayout layout=WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
  layout.bytesPerRow=v->nx*texel;
  layout.rowsPerImage=v->ny;
  const uint8_t *src=(const uint8_t *)v->data;
  for (unsigned z=0;z<v->nz;z+=slab) {
    unsigned d=v->nz-z<slab ? v->nz-z : slab;
    const void *from=src+z*plane*(v->f16 ? 8 : 4);
    if (widen) {
      const uint8_t *in=from;
      for (size_t i=0;i<4*d*plane;i++) wide[i]=bs_half_from_float(in[i]/255.f);
      from=wide;
    }
    target.origin.z=layer+z;
    WGPUExtent3D size={v->nx,v->ny,d};
    wgpuQueueWriteTexture(g->queue,&target,from,d*plane*texel,&layout,&size);
    // The queue holds a staging copy until it is submitted.
    wgpuQueueSubmit(g->queue,0,NULL);
    wgpuDevicePoll(g->device,true,NULL);
  }
  free(wide);
  return true;
}
const char *pt_media(Compute *g,TraceBuffers *b,const World *w,Batch *packet,Extras *extra) {
  Volume *t=&b->volume;
  Stack s=stack(w);
  packet->domain=(V4){s.width,s.height,s.depth,0};
  // A volume's texels never change under one version of the maps.
  uint64_t tag=w->maps->version*0x9e3779b97f4a7c15ull+1;
  for (unsigned k=0;k<s.count;k++) tag=(tag^s.vol[k]->map_index)*0x100000001b3ull;
  bool kept=t->tag==tag;
  if (!pt_open_volume(g,t,s.width,s.height,s.depth,
                      s.half ? WGPUTextureFormat_RGBA16Float : WGPUTextureFormat_RGBA8Unorm))
    return "cannot allocate Scene3D Medium3D volumes";
  kept=kept && t->tag==tag;
  size_t words=pt_media_words(w,packet);
  V4 *out=calloc(words,sizeof(V4));
  if (!out) return "cannot stage Scene3D Medium3D";
  records(w,&s,packet->clusters,out);
  bs_push(g);
  wgpuQueueWriteBuffer(g->queue,b->aux.handle,packet->coal*sizeof(V4),out,words*sizeof(V4));
  free(out);
  bool ok=true;
  for (unsigned k=0;ok && !kept && k<s.count;k++) ok=upload(g,t,s.vol[k],s.layer[k],s.half);
  if (!bs_pop(g) || !ok) { t->tag=0; return "cannot upload Scene3D Medium3D volumes"; }
  t->tag=tag;
  pt_bind_volume(t,extra);
  return NULL;
}
