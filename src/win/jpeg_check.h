// Finds cut-off JPEG files that the Windows Imaging Component hides (src/win/jpeg_check.h).
//
// WIC reports success for a JPEG that stops early and fills the missing part with grey.
#ifndef BLOODSHOT_WIN_JPEG_CHECK_H
#define BLOODSHOT_WIN_JPEG_CHECK_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
static bool bs_is_jpeg(const uint8_t *d, size_t n) {
  return n >= 3 && d[0] == 0xFFu && d[1] == 0xD8u && d[2] == 0xFFu;
}
// True when picture data starts and an end marker follows it. Bytes after that marker are allowed:
// phones store a second picture or a short film there. A thumbnail's own end marker does not count,
// since it sits inside a segment that is skipped whole.
static bool bs_jpeg_whole(const uint8_t *d, size_t n) {
  bool scan = false;
  for (size_t pos = 2; pos + 1 < n;) {
    uint8_t marker = d[pos + 1];
    if (d[pos] != 0xFFu || marker == 0xFFu) {
      pos++; // coded picture data, or a fill byte
    } else if (marker == 0xD9u) {
      return scan;
    } else if (marker <= 0x01u || (marker >= 0xD0u && marker <= 0xD8u)) {
      pos += 2; // a marker without a length, or 0xFF inside picture data
    } else {
      if (n - pos < 4) return false;
      size_t len = (size_t)d[pos + 2] << 8 | d[pos + 3];
      if (len < 2 || len > n - pos - 2) return false;
      scan |= marker == 0xDAu;
      pos += 2 + len;
    }
  }
  return false;
}
#endif
