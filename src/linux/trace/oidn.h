// Open Image Denoise in place of the à trous filter: BLOODSHOT_DENOISE=oidn, or auto to take it
// when it is there. Loaded by ../oidn_lib.c; src/mac/pathtrace_oidn.h is its Metal counterpart.
#pragma once
#include "transport.h"

typedef enum { OidnOff, OidnAuto, OidnAsked } OidnMode;
#pragma GCC visibility push(hidden)
// Opens the library before anything is traced. OidnAuto turns to OidnOff when it can't be used.
const char *pt_oidn_begin(OidnMode *mode);
// Cleans the plate in place, joining its glossy light to it. When that fails the plate stays as it
// was: OidnAsked returns the error, OidnAuto says so and turns to OidnOff.
// `groups`: a bit for each light group to clean as well, by itself, with the same guides.
const char *pt_oidn(Exposure *e,OidnMode *mode,unsigned groups);
// BLOODSHOT_DENOISE_GROUPS=1: the light group plates are to come out clean.
bool pt_oidn_groups(void);
#pragma GCC visibility pop
