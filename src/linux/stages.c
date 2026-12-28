#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "stages.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <time.h>
#endif

static _Thread_local struct { bool open; double last,ms[BsStages]; } now;
double bs_clock_ms(void) {
#ifdef _WIN32
  LARGE_INTEGER freq,counter;
  QueryPerformanceFrequency(&freq);
  QueryPerformanceCounter(&counter);
  return (double)counter.QuadPart/(double)freq.QuadPart*1000.0;
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC,&ts);
  return (double)ts.tv_sec*1000.0+(double)ts.tv_nsec*1e-6;
#endif
}
static void line(void) {
  if (!now.open) return;
  bs_stage(BsStageOutput);
  double total=0;
  for (unsigned j=0;j<BsStages;j++) total+=now.ms[j];
  fprintf(stderr,"frame: %.0f ms (trace %.0f, filter %.0f, shafts %.0f, grade and readback %.0f, output and next scene %.0f)\n",
          total,now.ms[BsStageTrace],now.ms[BsStageFilter],now.ms[BsStageShafts],now.ms[BsStageGrade],now.ms[BsStageOutput]);
  now.open=false;
}
void bs_stage(unsigned stage) {
  if (!now.open) return;
  double t=bs_clock_ms();
  now.ms[stage]+=t-now.last;
  now.last=t;
}
void bs_stage_frame(void) {
  if (!getenv("BLOODSHOT_GPU_INFO")) return;
  static _Thread_local bool registered;
  if (!registered) registered=atexit(line)==0;
  line();
  now.open=true;
  now.last=bs_clock_ms();
  for (unsigned j=0;j<BsStages;j++) now.ms[j]=0;
}
