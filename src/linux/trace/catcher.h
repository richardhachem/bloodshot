// Material3D.shadow_catcher: a surface that only the camera meets, and of which a transparent
// film keeps only the shadow. gpu/catcher.wgsl.inc takes the same samples: change both together.
#pragma once
#include "transport.h"

// Sums over the camera samples of a pixel. `share` is the part of the picture that a catcher
// fills, `open` the light it would receive alone, `lost` what the other objects keep from it.
// `power` adds up the squares of `open`, for the noise of lost/open. `clear` is the film's
// transparency before the filter.
typedef struct PtCatch {
  float share,open,lost,power,clear;
} PtCatch;
#pragma GCC visibility push(hidden)
// One camera sample that met a catcher, after glass that let through the part `through`.
PtCatch pt_catch(const World *w,Hit h,Ray r,float time,float through,Net n,unsigned key);
// Turns the sums of a finished plate into opacity of its film. `share` is the pixel's mean
// here. Smooths the shadow first where `passes` is not zero.
const char *pt_catch_film(const Exposure *e,unsigned passes);
#pragma GCC visibility pop
