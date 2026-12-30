// What light_pick.h needs of each lamp, worked out once a frame for light.wgsl.inc.
// It travels in the uniform block, which the shader reads for next to nothing.
// The shader keeps only the part that depends on the point it lights.
#pragma once

#include "../light_pick.h"

// lamp_pick in film.wgsl.inc; `kind` in the shader's LampKind constants.
enum { LampDistant=1, LampPoint=2, LampOmni=4, LampTwoSided=8, LampCone=16, LampBack=32 };
static_assert(PT_SMALL_LIGHT_PICK_MAX==LampPicks);

static void put3(float *to,V v) { to[0]=v.x; to[1]=v.y; to[2]=v.z; }
static void pick_lamp(const World *w,unsigned id,LampPick *out) {
  const Object *o=w->objects+id;
  const Material *m=&o->m;
  float kind=m->finish.w;
  *out=(LampPick){.id=id,.cos_e=-1.f,.cos_outer=-1.f,.cos_in=1.f};
  if (!(o->pmf>0.f)) return;
  out->pmf=o->pmf;
  if (pt_is_distant_light(o)) { out->kind=LampDistant; return; }
  float energy=lt_emit_energy(m->emit.xyz);
  if (!(energy>0.f)) return;
  bool point=kind==BS_DRAW_POINT_LIGHT;
  V z=m->z.xyz;
  float z2=dot(z,z);
  bool valid=z2>1.e-24f && isfinite(z2);
  if (valid) z*=1.f/sqrtf(z2);
  put3(out->center,m->origin.xyz);
  out->kind=point ? LampPoint : 0;
  if (point) {
    float r=fmaxf(0.f,m->lamp.z);
    out->r2=r*r;
    out->flux=energy;
    out->x[0]=fmaxf(0.f,m->cone.z);
    if (m->cone.y>=0.f && valid) {
      put3(out->z,z);
      out->cos_e=out->cos_outer=m->cone.y;
      out->cos_in=m->cone.x;
      out->back=r;
      out->kind|=LampCone|LampBack;
    } else out->kind|=LampOmni;
    return;
  }
  V dp=m->x.xyz+m->y.xyz,dm=m->x.xyz-m->y.xyz;
  bool spot=valid && kind==BS_DRAW_SPOT;
  bool one_sided=valid && kind==BS_DRAW_STUDIO_LIGHT && m->cone.x>0.f;
  out->r2=0.25f*fmaxf(dot(dp,dp),dot(dm,dm));
  out->flux=o->area*energy*((kind==BS_DRAW_DIFFUSER || kind==BS_DRAW_SILK) ? 0.25f : 1.f);
  put3(out->x,m->x.xyz);
  put3(out->y,m->y.xyz);
  put3(out->z,z);
  out->cos_e=spot ? m->cone.y : 0.f;
  if (spot) {
    out->cos_outer=m->cone.y;
    out->cos_in=m->cone.x;
    out->flux*=pt_spot_door_tighten(m,&out->cos_e,NULL);
    out->kind|=LampCone;
  } else if (!one_sided) out->kind|=valid ? LampTwoSided : LampOmni;
  if ((spot || one_sided) && out->cos_e>=0.f) {
    out->back=0.5f*(fabsf(dot(z,m->x.xyz))+fabsf(dot(z,m->y.xyz)));
    out->kind|=LampBack;
  }
}
static void pick_lamps(const World *w,Batch *batch) {
  batch->distant_mass=batch->finite_mass=0.f;
  if (!pt_small_light_active(w)) return;
  for (unsigned k=0;k<w->light_count;k++) {
    LampPick *lamp=batch->lamp+k;
    pick_lamp(w,w->lights[k],lamp);
    *(lamp->kind&LampDistant ? &batch->distant_mass : &batch->finite_mass)+=lamp->pmf;
  }
}
