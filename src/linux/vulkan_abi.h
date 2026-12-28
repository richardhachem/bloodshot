// The few Vulkan declarations that gpu_cards.c needs. The Windows toolchain has no Vulkan
// headers, and the loader is opened at run time so that a PC without Vulkan still starts.
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef _WIN32
#define VK_CALL __stdcall
#else
#define VK_CALL
#endif

typedef struct VkInstance_T *VkInstance;
typedef struct VkPhysicalDevice_T *VkPhysicalDevice;
typedef void(VK_CALL *VkAnyFn)(void);
enum {
  VkApplicationInfoType = 0,
  VkInstanceCreateInfoType = 1,
  VkProperties2Type = 1000059001,
  VkIdPropertiesType = 1000071004,
  VkDriverPropertiesType = 1000196000,
  VkPciPropertiesType = 1000212000,
  VkDriverDozen = 23, // Direct3D 12 behind Vulkan
};
typedef struct {
  uint32_t type;
  const void *next;
  const char *app;
  uint32_t app_version;
  const char *engine;
  uint32_t engine_version,api;
} VkApplication;
typedef struct {
  uint32_t type;
  const void *next;
  uint32_t flags;
  const VkApplication *app;
  uint32_t layer_count;
  const char *const *layers;
  uint32_t extension_count;
  const char *const *extensions;
} VkInstanceInfo;
typedef struct {
  uint32_t type;
  void *next;
  uint8_t device[16],driver[16],luid[8];
  uint32_t node_mask,luid_valid;
} VkIdProperties;
typedef struct {
  uint32_t type;
  void *next;
  uint32_t id;
  char name[256],info[256];
  uint8_t conformance[4];
} VkDriverProperties;
typedef struct {
  uint32_t type;
  void *next;
  uint32_t domain,bus,device,function;
} VkPciProperties;
typedef struct {
  uint32_t type;
  void *next;
  uint32_t api,driver,vendor,device,kind; // kind: 1 integrated, 2 discrete, 3 virtual, 4 CPU
  char name[256];
  uint8_t cache_uuid[16];
  uint64_t limits[80]; // limits and sparse properties, 528 bytes
} VkProperties;
typedef struct {
  uint32_t type_count;
  uint32_t types[32][2];
  uint32_t heap_count;
  struct {
    uint64_t size;
    uint32_t flags; // 1: device local
  } heaps[16];
} VkMemory;
typedef struct {
  char name[256];
  uint32_t version;
} VkExtension;
_Static_assert(offsetof(VkProperties,limits)-offsetof(VkProperties,api)==296,"VkPhysicalDeviceProperties");
_Static_assert(sizeof(VkMemory)==520,"VkPhysicalDeviceMemoryProperties");

typedef VkAnyFn(VK_CALL *VkProcFn)(VkInstance,const char *);
typedef int32_t(VK_CALL *VkCreateFn)(const VkInstanceInfo *,const void *,VkInstance *);
typedef void(VK_CALL *VkDestroyFn)(VkInstance,const void *);
typedef int32_t(VK_CALL *VkDevicesFn)(VkInstance,uint32_t *,VkPhysicalDevice *);
typedef void(VK_CALL *VkPropertiesFn)(VkPhysicalDevice,VkProperties *);
typedef void(VK_CALL *VkMemoryFn)(VkPhysicalDevice,VkMemory *);
typedef int32_t(VK_CALL *VkExtensionsFn)(VkPhysicalDevice,const char *,uint32_t *,VkExtension *);
