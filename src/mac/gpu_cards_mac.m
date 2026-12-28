// The Mac's graphics cards for `--gpus`. Bloodshot renders on the system default device, so
// BLOODSHOT_GPU, which chooses a card on Windows and Linux (linux/gpu_cards.c), is refused.
#import <Metal/Metal.h>

#include <stdlib.h>
#include <string.h>

#include "err_shared.h"

#pragma GCC visibility push(hidden)

BLOODSHOT_EXPORT uint64_t bloodshot_gpu_card(uint32_t index, uint64_t *numbers, uint64_t n, uint8_t *text, uint64_t cap) {
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (!device) return 0;
        if (index > 0 || n < 3 || cap == 0) return 1;
        numbers[0] = device.recommendedMaxWorkingSetSize;
        numbers[1] = 1;
        numbers[2] = 0;
        snprintf((char *)text, cap, "%s\n\n\n", device.name.UTF8String);
        return 1;
    }
}

BLOODSHOT_EXPORT uint64_t bloodshot_gpu_check(uint8_t *error, uint64_t cap) {
    const char *asked = getenv("BLOODSHOT_GPU");
    if (!asked || !asked[0]) return 0;
    return bs_err_copy("BLOODSHOT_GPU chooses a card on Windows and Linux only; unset it on macOS", BS_ERROR_CAP, error, cap);
}
