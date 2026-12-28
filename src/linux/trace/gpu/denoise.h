#pragma once
#include "../../compute.h"
#include "../transport.h"

// One per thread, beside its device: a 1080p plate holds about 400 MB, and
// a larger one no more, because it goes through in strips.
typedef struct {
  WGPUDevice device;
  WGPUComputePipeline pipe;
  Storage batch,surfaces,keys,light[2],up[3],read;
  bool off;
} Denoise;
