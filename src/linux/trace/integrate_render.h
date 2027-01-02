// Private frame-dispatch and plate-render entry points (pt_raw, pt_render) for
// integrate.c. Included solely by src/linux/trace/integrate.c after pixels().
#pragma once
#include <stdio.h>

// Split short, wide regions into horizontal spans so bs_rows (capped at 32
// workers) does not leave cores idle on 1-row or few-row crops. Each pixel's
// RNG and writes depend solely on (x, y), so output stays bit-exact.
enum { PtSpanMinWidth=64u,PtSpanMaxRows=32u,PtSpanPixels=32u };
typedef struct { Exposure *e; unsigned cols; bool simple; } PtSpanJob;
static void trace_span(void *ptr,unsigned idx) {
  const PtSpanJob *j=ptr;
  Exposure *e=j->e;
  unsigned y=e->roi_y+idx/j->cols,col=idx%j->cols;
  unsigned x0=e->roi_x+col*PtSpanPixels,end=e->roi_x+e->roi_w;
  unsigned x1=end-x0<PtSpanPixels ? end : x0+PtSpanPixels;
  if (j->simple) direct_range(e,y,x0,x1); else full_range(e,y,x0,x1);
}

const char *pt_raw(Scene *s,Exposure *e) {
  bool dispatched=false;
  e->has_glossy=false;
  e->has_matte=false;
  e->has_groups=false;
  const char *err=pt_gpu(s,e,&dispatched);
  if (dispatched) plate_roi_reset(e);
  e->on_gpu=dispatched;
  if (!err && !dispatched) {
    if (!(e->control&Generic)) pt_specialize(e->world);
    err=pt_bake(e);
    if (!err) err=pt_seed_di(e);
    const World *w=e->world;
    bool simple=!err && !(e->control&Generic) && w->c[BS_CAM_BOUNCES]==1 && !w->glass && !w->fire &&
                !e->di && !e->grid && !w->panes && !w->mediums && !w->stellar && !haze(w->c);
    if (!err) {
      if (e->cropped) plate_clear_roi(e);
      if (e->roi_h>0u && e->roi_h<PtSpanMaxRows && e->roi_w>=PtSpanMinWidth) {
        PtSpanJob job={e,(e->roi_w-1u)/PtSpanPixels+1u,simple};
        bs_rows(e->roi_h*job.cols,trace_span,&job);
      } else {
        bs_rows(e->roi_h,simple ? direct_row : row,e);
      }
      if (e->glossy) e->has_glossy=true;
      if (e->matte) e->has_matte=true;
      if (e->groups) e->has_groups=true;
    }
    free(e->di); e->di=NULL;
    free(e->grid); e->grid=NULL;
  }
  return err;
}
const char *pt_render(Scene *s,unsigned w,unsigned h,const float *backdrop,float *out,float *hit) {
  if (!w || !h || (uint64_t)w*h>33554432 || !out) return "invalid Scene3D dimensions";
  const float *c=s->packet;
  if (s->fire) {
    bool active=false;
    for (unsigned k=CameraWords;k<s->stride;k+=DrawWords)
      active|=c[k+BS_DRAW_KIND_SLOT]==BS_DRAW_PLUME;
    if (!active) pt_quench(s);
  }
  if (c[BS_CAM_HISTORY_COUNT] && backdrop) return "temporal exposures need the environment for background";
  if (s->transparent && backdrop) return "Scene3D film_transparent leaves the background empty; remove the backdrop plate";
  if (s->transparent && s->reveal.mode) return "Scene3D film_transparent cannot combine with pass_reveal";
  OidnMode oidn;
  const char *error=pt_oidn_begin(&oidn);
  if (error) return error;
  if (oidn && c[BS_CAM_HISTORY_COUNT]) {
    if (oidn==OidnAsked) return "BLOODSHOT_DENOISE=oidn cannot clean Temporal3D exposures here yet; use auto or unset it";
    oidn=OidnOff;
  }
  World world;
  error=pt_world(&world,s,c);
  size_t n=(size_t)w*h;
  Exposure e={.world=&world,.width=w,.height=h,.roi_w=w,.roi_h=h,.control=s->control,.backdrop=backdrop,
    .mean_guides=oidn!=OidnOff};
  V4 *tmp=NULL;
  PlateScratch *ps=NULL;
  bool owned=true;
  PtAov aov={0};
  if (!error) error=pt_aov_begin(&aov,(unsigned)c[BS_CAM_DENOISE_PASSES],w,h);
  if (error) goto done;
  bool need_denoise=c[BS_CAM_DENOISE_PASSES]!=0;
  bool filter_here=(need_denoise || oidn) && !c[BS_CAM_HISTORY_COUNT];
  bool need_guide=filter_here || s->reveal.mode!=0u || (aov.mask&PtAovGuides)!=0;
  bool need_media=(aov.mask&PtAovMedia)!=0;
  bool need_matte=(aov.mask&PtAovMatte)!=0;
  bool need_groups=(aov.mask&PtAovLightGroups)!=0;
  bool clean_groups=need_groups && pt_oidn_groups();
  if (clean_groups && !oidn) {
    error="BLOODSHOT_DENOISE_GROUPS=1 cleans light groups with Open Image Denoise; set BLOODSHOT_DENOISE=oidn too";
    goto done;
  }
  if ((ps=plate_acquire(n))) {
    owned=false;
    void *po=plate_grow(ps->output,&ps->out_cap,sizeof(V4)*n);
    if (po) ps->output=po;
    e.output=po;
    if (need_guide) {
      void *pg=plate_grow(ps->guide,&ps->guide_cap,sizeof(Guide)*n);
      if (pg) ps->guide=pg;
      e.guide=pg;
    }
    if (need_denoise) {
      void *pg=plate_grow(ps->glossy,&ps->glossy_cap,sizeof(V4)*n);
      if (pg) ps->glossy=pg;
      e.glossy=pg;
      void *pt=plate_grow(ps->tmp,&ps->tmp_cap,sizeof(V4)*2*n);
      if (pt) ps->tmp=pt;
      tmp=pt;
    }
  } else {
    e.output=malloc(sizeof(V4)*n);
    if (need_guide) e.guide=malloc(sizeof(Guide)*n);
    if (need_denoise) { e.glossy=malloc(sizeof(V4)*n); tmp=malloc(sizeof(V4)*2*n); }
  }
  if (need_media) e.media=malloc(sizeof(PtMedia)*n);
  if (need_matte) e.matte=malloc(sizeof(V)*n);
  if (need_groups) e.groups=malloc(sizeof(PtLightGroups)*n);
  if (world.transparent) e.film=malloc(sizeof(PtFilm)*2*n);
  if (world.catcher) e.caught=calloc(n,sizeof(PtCatch));
  if (!e.output || (world.transparent && !e.film) || (world.catcher && !e.caught) || (need_guide && !e.guide) || (need_media && !e.media) || (need_matte && !e.matte) || (need_groups && !e.groups) || (need_denoise && (!e.glossy || !tmp))) {
    error="Scene3D plate allocation failed"; goto done;
  }
  bool need_ggx=false,need_aniso=false;
  for (unsigned j=0;j<world.count+world.sphere_clouds;j++) {
    const Object *o=&world.objects[j];
    const Material *m=&o->m;
    if (m->finish.w) continue;
    const BsMatExt *me=o->ext;
    bool painted=j<world.count && ((o->canopy ? o->canopy : &world.bank->meshes[o->mesh])->span.count&PaintBit)!=0u;
    if ((m->film.w!=1.f && m->surface.z>0.f) || m->emit.w || m->finish.x ||
        m->pbr.x!=0.f || m->pbr.z!=0.f || painted || (me && me->present_bits)) {
      need_ggx=true;
      if (m->optic.x!=0.f || (m->cone.w>=9.f && m->cone.w<=12.f) ||
          (me && (me->weave_warp || (me->present_bits&(1u<<BS_MAT_EXT_ANISOTROPY))))) {
        need_aniso=true;
        break;
      }
    }
  }
  if (need_aniso) pt_init_ggx_aniso();
  else if (need_ggx) pt_init_ggx();
  pt_init_samples();
  s->stellar=world.stellar && !c[BS_CAM_DENOISE_PASSES];
  e.lens=pt_lens(c,0);
  plate_resolve_roi(&e,&world,c);
  error=c[BS_CAM_HISTORY_COUNT] ? pt_temporal(s,&e,tmp) : pt_raw(s,&e);
  if (error) goto done;
  bs_stage(BsStageTrace);
  uint32_t tick=(uint32_t)c[BS_CAM_SAMPLE_TICK];
  if ((aov.mask&PtAovDefault) && (error=pt_aov_write(&aov,PtAovDefault,&e,tick))) goto done;
  if (e.caught) for (size_t j=0;j<n;j++) e.caught[j].clear=e.film[j].clear;
  // Open Image Denoise also cleans the caustics, as on macOS. It leaves see-through pixels alone,
  // so a caught shadow is still to come: its own filter then runs at least three passes.
  bool early=oidn!=OidnOff;
  unsigned passes=filter_here ? (unsigned)c[BS_CAM_DENOISE_PASSES] : 0u;
  if (early && ((error=pt_photons(&e)) || (error=pt_oidn(&e,&oidn,clean_groups && e.has_groups ? aov.mask/PtAovGroup0&0xffu : 0u)))) goto done;
  if (filter_here && need_denoise && !oidn) pt_filter(&e,tmp);
  if (e.caught && (error=pt_catch_film(&e,oidn && passes<3 ? 3 : passes))) goto done;
  if (!early && (error=pt_photons(&e))) goto done;
  bs_stage(BsStageFilter);
  if ((error=pt_shafts(s,&e))) goto done;
  bs_stage(BsStageShafts);
  if ((aov.mask&(PtAovMedia|PtAovMatte|PtAovLightGroups)) && (error=pt_aov_write(&aov,PtAovMedia|PtAovMatte|PtAovLightGroups,&e,tick))) goto done;
  if (s->reveal.mode) pt_reveal_apply(&e,&s->reveal);
  for (size_t j=0;j<n;j++) {
    V4 v=e.output[j];
    if (!finite3(v.xyz) || !isfinite(v.w)) {
      if (getenv("BLOODSHOT_GPU_INFO"))
        fprintf(stderr,"trace: non-finite final x=%zu y=%zu r=%g g=%g b=%g w=%g\n",
                j%w,j/w,v.x,v.y,v.z,v.w);
      error="non-finite Scene3D sample";
      goto done;
    }
    for (int k=0;k<4;k++)
      out[4*j+k]=bound(v[k],0,65000);
    if (e.film) out[4*j+3]=1-e.film[j].clear;
    if (hit) hit[j]=e.film ? e.film[j].hit : 1;
  }
done:
  free(e.film);
  free(e.caught);
  free(e.media);
  free(e.matte);
  free(e.groups);
  if (ps) ps->busy=false;
  else if (owned) {
    free(e.output);
    free(e.glossy);
    free(e.guide);
    free(tmp);
  }
  pt_release(&world);
  return error;
}
