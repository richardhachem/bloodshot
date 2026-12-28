// Display optics work on owned floating point planes; no sRGB round trip.
#pragma once
#include "trace/world.h"

#include "bloom.h"
typedef struct {
  Scene scene;
  bool traced,active,stellar;
  // Trace3D.film_transparent: `sample` and `sum` hold premultiplied light, and `cover` the
  // shutter's mean (hit, opacity) of PtFilm. `hit` is the last sample's plane.
  bool transparent;
  float *hit;
  Raster cover;
  Raster sample,sum;
} Negative;

static inline V bs_finite_rgb(V c) {
  return v3(isfinite(c.x) ? c.x : 0.f, isfinite(c.y) ? c.y : 0.f, isfinite(c.z) ? c.z : 0.f);
}
static inline V4 tap(Raster p,int x,int y) {
  if (!p.px || !p.w || !p.h) return (V4){0};
  x=x<0 ? 0 : (unsigned)x<p.w ? x : (int)p.w-1;
  y=y<0 ? 0 : (unsigned)y<p.h ? y : (int)p.h-1;
  return p.px[(size_t)y*p.w+(size_t)x];
}
static inline V4 field(Raster p,float x,float y) {
  if (!p.px || !p.w || !p.h) return (V4){0};
  x=fminf((float)(p.w-1),fmaxf(0.f,x)); y=fminf((float)(p.h-1),fmaxf(0.f,y));
  int i=x,j=y;
  float a=x-i,b=y-j;
  return ((1-a)*tap(p,i,j)+a*tap(p,i+1,j))*(1-b)+((1-a)*tap(p,i,j+1)+a*tap(p,i+1,j+1))*b;
}
typedef struct {
  Raster spread;
  V2 centre,size;
  float rms,flux,core,bundle,scale;
  bool stellar,lit;
} Stop;
// Strength of the aperture's star; a negative slot inherits the bloom.
static inline float bs_star(const float *g) {
  return g[BS_CINEMA_STAR]>=0.f ? fminf(BS_CINEMA_STAR_MAX,g[BS_CINEMA_STAR]) : fmaxf(0.f,g[BS_CINEMA_BLOOM]);
}
static inline bool bs_has_stop(const float *g) {
  float star=bs_star(g);
  return star>0.f || (g[BS_CINEMA_PYRAMID]>=1 && (g[BS_CINEMA_VEIL]>0 || g[BS_CINEMA_COATING]>0));
}
static inline float bs_stop_radius(unsigned half_h) { return fmaxf(4,42.f*half_h/540); }
// Gate weave and flicker: one triangular draw per frame seed.
static inline uint32_t bs_seed_hash(uint32_t x) {
  x ^= x >> 16; x *= 0x7feb352du;
  x ^= x >> 15; x *= 0x846ca68bu;
  return x ^ (x >> 16);
}
static inline float bs_seed_tri(uint32_t seed, uint32_t a, uint32_t b) {
  float fa = (bs_seed_hash(seed ^ a) >> 8) * (1.f / 16777216.f);
  float fb = (bs_seed_hash(seed ^ b) >> 8) * (1.f / 16777216.f);
  return fa + fb - 1.f;
}
typedef struct GradePlate GradePlate;
#pragma GCC visibility push(hidden)
bool bs_stop(Stop *stop,Raster p,const float *g,bool stellar);
// Centroid and flux of the light above the aperture's cutoff. Fills everything but the spread,
// and the half-size excess when `energy` is given. False only if memory runs out.
bool bs_meter(Stop *stop,Raster p,const float *g,bool stellar,V4 *energy);
V bs_diffraction(const Stop *s,float u,float v,const float *g);
const char *bs_expose(Negative *film,unsigned w,unsigned h,unsigned flags,float weight,
                      const float *backdrop);
const char *bs_develop(Negative *film,const float *grade,uint32_t seed);
// With a GPU target, `to->done` says that its plate holds the frame; otherwise film->sample does.
const char *bs_develop_print(Negative *film,const float *grade,uint32_t seed,GradePlate *to);
#pragma GCC visibility pop
