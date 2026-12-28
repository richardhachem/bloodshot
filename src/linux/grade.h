// The film grade on the canvas device, where the frame already lives. negative.c and optics.h
// stay the reference; they also grade when a call here returns false: a software adapter, a
// frame over the device limits, a wgpu error, or BLOODSHOT_GPU_GRADE=0.
#pragma once
#include "compute.h"
#include "negative.h"

// Pipelines and buffers. A canvas owns one, opens it on its first graded frame and closes it
// before it lets go of the device.
typedef struct Grade Grade;

typedef struct {
  Grade **state;
  WGPUInstance instance; // NULL on a device that the UI owns
  WGPUDevice device;
  WGPUBuffer pixels; // packed sRGB rows of `stride` texels, or linear RGBA32Float when stride is 0
  WGPUBuffer params; // the shutter's uniform block, for the grain seed
  uint32_t w,h,stride;
  const float *grade; // BS_CINEMA_SLOTS
} GradeSheet;

struct GradePlate {
  Grade **state;
  WGPUInstance instance;
  WGPUDevice device;
  WGPUBuffer plate; // w*h RGBA32Float
  bool done; // the plate buffer holds the developed frame
};

#pragma GCC visibility push(hidden)
void bs_grade_close(Grade **state);
// `out` receives tight rows in the format of `pixels`.
bool bs_grade_sheet(const GradeSheet *sheet,void *out);
bool bs_grade_plate(const GradePlate *to,Raster film,bool stellar,const float *grade,uint32_t seed);
#pragma GCC visibility pop
