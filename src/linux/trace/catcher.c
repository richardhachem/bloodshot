// The shadow on an invisible floor. Every sample connects the same rays twice, without and
// with the other objects, so a floor in full light loses exactly nothing.
#include "catcher.h"
#include "medium.h"
#include "../rows.h"

PtCatch pt_catch(const World *w,Hit h,Ray r,float time,float through,Net n,unsigned key) {
  PtCatch out={.share=through};
  V g=pt_surface(w,h,r,time,0,basis(r.d),false,false).geometric;
  if (dot(g,r.d)>0) g=-g;
  V p=offset(r.o+h.t*r.d,g);
  for (int k=0;k<2;k++) {
    // First a lamp or a texel of the dome, then the plain sky over the cosine.
    Source s={.length=FLT_MAX};
    if (!k) {
      if (!w->light_count && !w->dome) continue;
      s=pt_propose(w,p,draw(n,key+5),draw(n,key+6),draw(n,key+7),false);
      if (!(s.pdf>0)) continue;
      s.radiance*=hi(0,dot(g,s.direction))/(PI*s.pdf);
    } else {
      float radius=draw(n,key+9);
      V2 d=disk(draw(n,key+8),radius);
      s.direction=mul(basis(g),v3(d.x,d.y,sqrtf(1-radius)));
      const float *c=w->c;
      s.radiance=load3(c+BS_CAM_SKY_R)+load3(c+BS_CAM_ZENITH_R)*powf(sat(s.direction.y),c[BS_CAM_DOME_POWER]);
    }
    float open=lum(s.radiance)*through;
    if (!(open>0 && open<1.e30f)) continue;
    unsigned seed=hash32(n.seed+n.sample*53+key+(unsigned)k);
    V seen=pt_visibility_med(w,p,s.direction,s.length,time,0,s.ignore|PtLampsPass,0u,seed,NULL);
    out.open+=open;
    out.lost+=hi(0,open-lum(s.radiance*seen)*through);
  }
  out.power=sq(out.open);
  return out;
}

// An à trous filter over the shadow alone. Pixels count by how much catcher they hold, so
// neither the objects nor the empty background bleed in, and no light leaves the outline.
typedef struct { float shade,noise; } Shadow1;
typedef struct {
  const Exposure *e;
  const Shadow1 *from;
  Shadow1 *to;
  int step;
} Soften;
static inline const PtCatch *caught_at(const Exposure *e,int x,int y) {
  if (x<0 || y<0 || x>=(int)e->width || y>=(int)e->height) return NULL;
  const PtCatch *c=e->caught+(size_t)y*e->width+x;
  return c->open>0 && c->share>0 ? c : NULL;
}
static void measure_row(void *ptr,unsigned row) {
  Soften *f=ptr;
  const Exposure *e=f->e;
  int y=(int)(e->roi_y+row);
  for (int x=(int)e->roi_x,end=x+(int)e->roi_w;x<end;x++) {
    const PtCatch *c=caught_at(e,x,y);
    Shadow1 *to=f->to+(size_t)y*e->width+x;
    *to=(Shadow1){0};
    if (!c) continue;
    // A few samples can all miss a light shadow. The neighbours tell how noisy that is.
    float open=0,lost=0;
    for (int j=-1;j<=1;j++) for (int i=-1;i<=1;i++) {
      const PtCatch *q=caught_at(e,x+i,y+j);
      if (q) { open+=q->open; lost+=q->lost; }
    }
    float mean=sat(lost/open);
    *to=(Shadow1){sat(c->lost/c->open),mean*(1-mean)*lo(1,c->power/sq(c->open))};
  }
}
static void soften_row(void *ptr,unsigned row) {
  static const float tap[3]={.375f,.25f,.0625f};
  Soften *f=ptr;
  const Exposure *e=f->e;
  int y=(int)(e->roi_y+row);
  for (int x=(int)e->roi_x,end=x+(int)e->roi_w;x<end;x++) {
    size_t at=(size_t)y*e->width+x;
    Shadow1 mid=f->from[at];
    f->to[at]=mid;
    if (!caught_at(e,x,y)) continue;
    float sum=0,noise=0,mass=0;
    for (int j=-2;j<=2;j++) for (int i=-2;i<=2;i++) {
      int qx=x+i*f->step,qy=y+j*f->step;
      const PtCatch *c=caught_at(e,qx,qy);
      if (!c) continue;
      Shadow1 q=f->from[(size_t)qy*e->width+qx];
      float gap=q.shade-mid.shade;
      float k=tap[i<0 ? -i : i]*tap[j<0 ? -j : j]*c->share*expf(-sq(gap)/(8*(mid.noise+q.noise)+1.e-8f));
      sum+=k*q.shade; noise+=k*k*q.noise; mass+=k;
    }
    if (mass>0) f->to[at]=(Shadow1){sum/mass,noise/sq(mass)};
  }
}
// Takes the shadow off what the film lets through. The film's own filter carries
// transparency over an outline into pixels that hold none: those take their neighbours' shade.
static void shade_row(void *ptr,unsigned row) {
  Soften *f=ptr;
  const Exposure *e=f->e;
  int y=(int)(e->roi_y+row);
  for (int x=(int)e->roi_x,end=x+(int)e->roi_w;x<end;x++) {
    size_t at=(size_t)y*e->width+x;
    PtFilm *film=e->film+at;
    if (!(film->clear>0)) continue;
    const PtCatch *c=e->caught+at;
    float shade=f->from[at].shade*c->share,clear=c->clear;
    for (int k=0;k<f->step && !(clear>0);k++) for (int j=-2;j<=2;j++) for (int i=-2;i<=2;i++) {
      int qx=x+i*(1<<k),qy=y+j*(1<<k);
      if (qx<0 || qy<0 || qx>=(int)e->width || qy>=(int)e->height) continue;
      size_t q=(size_t)qy*e->width+qx;
      shade+=f->from[q].shade*e->caught[q].share;
      clear+=e->caught[q].clear;
    }
    if (!(shade>0 && clear>0)) continue;
    float black=film->clear*sat(shade/clear);
    film->hit+=lo(black,1-film->hit);
    film->clear-=black;
  }
}
const char *pt_catch_film(const Exposure *e,unsigned passes) {
  size_t n=(size_t)e->width*e->height;
  Shadow1 *plane=calloc(2*n,sizeof *plane);
  if (!plane) return "cannot allocate Scene3D shadow catcher";
  Soften f={.e=e,.to=plane};
  bs_rows(e->roi_h,measure_row,&f);
  f.from=plane; f.to=plane+n;
  for (unsigned j=0;j<passes;j++) {
    f.step=1<<j;
    bs_rows(e->roi_h,soften_row,&f);
    Shadow1 *done=f.to;
    f.to=(Shadow1 *)f.from; f.from=done;
  }
  f.step=(int)passes;
  bs_rows(e->roi_h,shade_row,&f);
  free(plane);
  return NULL;
}
