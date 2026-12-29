// Open Image Denoise 2.x, loaded while the program runs: nothing links to it. This side knows the
// library, its device and the graphics cards; trace/oidn.c knows the plate.
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct OIDNDeviceImpl *OidnDevice;
typedef struct OIDNBufferImpl *OidnBuffer;
typedef struct OIDNFilterImpl *OidnFilter;
// The values of upstream's include/OpenImageDenoise/oidn.h.
enum { OidnCpu=1, OidnCuda=3, OidnFloat3=3, OidnFast=4, OidnBalanced=5, OidnHigh=6, OidnOnHost=1, OidnOnDevice=2 };
typedef struct {
  OidnDevice (*new_device)(int);
  OidnDevice (*new_by_uuid)(const void *);
  OidnDevice (*new_by_pci)(int,int,int,int);
  void (*release_device)(OidnDevice);
  void (*commit_device)(OidnDevice);
  int (*device_error)(OidnDevice,const char **);
  int (*device_int)(OidnDevice,const char *);
  void (*set_device_int)(OidnDevice,const char *,int);
  void (*set_device_bool)(OidnDevice,const char *,bool);
  OidnBuffer (*new_buffer)(OidnDevice,size_t,int);
  void (*release_buffer)(OidnBuffer);
  void *(*buffer_data)(OidnBuffer);
  void (*write_buffer)(OidnBuffer,size_t,size_t,const void *);
  void (*read_buffer)(OidnBuffer,size_t,size_t,void *);
  OidnFilter (*new_filter)(OidnDevice,const char *);
  void (*release_filter)(OidnFilter);
  void (*set_image)(OidnFilter,const char *,OidnBuffer,int,size_t,size_t,size_t,size_t,size_t);
  void (*set_bool)(OidnFilter,const char *,bool);
  void (*set_int)(OidnFilter,const char *,int);
  void (*commit_filter)(OidnFilter);
  void (*execute)(OidnFilter);
} OidnApi;
typedef struct {
  OidnApi api;
  OidnDevice device;
  int type; // OidnCpu, OidnCuda or another kind of card
  char name[256];
} Oidn;

#pragma GCC visibility push(hidden)
// One device per process. Every other call here wants the lock held.
void bs_oidn_lock(void);
void bs_oidn_unlock(void);
// Opens the library and its device once. False leaves the reason in err.
bool bs_oidn_open(Oidn **out,char *err,size_t cap);
// Moves to the CPU after the card failed for `why`. False when the card was asked for by name.
bool bs_oidn_to_cpu(const char *why,char *err,size_t cap);
// True without an error on the device; otherwise writes it to err after `what`.
bool bs_oidn_ok(const char *what,char *err,size_t cap);
double bs_oidn_ms(void);
#pragma GCC visibility pop
