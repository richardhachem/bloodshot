// Where a frame's time goes, one line per frame under BLOODSHOT_GPU_INFO.
#pragma once
enum { BsStageTrace, BsStageFilter, BsStageShafts, BsStageGrade, BsStageOutput, BsStages };
#pragma GCC visibility push(hidden)
double bs_clock_ms(void);
// Charge the time since the last call to `stage`. All of it counts, so whatever
// a stage doesn't name (scene evaluation, uploads) is in the one that follows.
void bs_stage(unsigned stage);
// The first exposure of a frame: closes the frame before it.
void bs_stage_frame(void);
#pragma GCC visibility pop
