// Finds damaged PNG image data that the Windows Imaging Component hides (src/win/png_check.h).
//
// WIC reports success for a truncated or corrupt IDAT stream and leaves the rows it could not
// decode blank, so the last row is one flat color. Only then is the stream worth walking: this
// reads the deflate codes without keeping their output and compares the length with the header.
#ifndef BS_WIN_PNG_CHECK_H
#define BS_WIN_PNG_CHECK_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct BsPngBits {
  const uint8_t *data;
  size_t size, pos, left; // the next byte, and how many remain in this IDAT chunk
  uint32_t hold, count;
  bool ended;
} BsPngBits;
typedef struct BsPngCodes {
  uint16_t count[16], symbol[288];
} BsPngCodes;

static uint32_t bs_png_word(const uint8_t *p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
// Moves to the next IDAT chunk. The caller has checked that every chunk fits in the file.
static bool bs_png_chunk(BsPngBits *s, size_t at) {
  while (at + 12u <= s->size) {
    uint32_t len = bs_png_word(s->data + at);
    if (len > s->size - at - 12u || !memcmp(s->data + at + 4, "IEND", 4)) return false;
    if (len && !memcmp(s->data + at + 4, "IDAT", 4)) {
      s->pos = at + 8u;
      s->left = len;
      return true;
    }
    at += 12u + len;
  }
  return false;
}
static uint32_t bs_png_bits(BsPngBits *s, uint32_t n) {
  while (s->count < n) {
    if (!s->left && !bs_png_chunk(s, s->pos + 4u)) {
      s->ended = true;
      return 0;
    }
    s->hold |= (uint32_t)s->data[s->pos++] << s->count;
    s->left--;
    s->count += 8;
  }
  uint32_t v = s->hold & ((1u << n) - 1u);
  s->hold >>= n;
  s->count -= n;
  return v;
}
static bool bs_png_codes(BsPngCodes *c, const uint8_t *len, unsigned n) {
  uint16_t at[16] = {0};
  memset(c, 0, sizeof *c);
  for (unsigned i = 0; i < n; i++) c->count[len[i]]++;
  c->count[0] = 0;
  int left = 1;
  for (unsigned i = 1; i < 16; i++) {
    left = 2 * left - c->count[i];
    if (left < 0) return false;
    if (i < 15) at[i + 1] = (uint16_t)(at[i] + c->count[i]);
  }
  for (unsigned i = 0; i < n; i++)
    if (len[i]) c->symbol[at[len[i]]++] = (uint16_t)i;
  return true;
}
static int bs_png_symbol(BsPngBits *s, const BsPngCodes *c) {
  int code = 0, first = 0, index = 0;
  for (unsigned i = 1; i < 16 && !s->ended; i++) {
    code |= (int)bs_png_bits(s, 1);
    int count = c->count[i];
    if (code - count < first) return c->symbol[index + (code - first)];
    index += count;
    first = (first + count) << 1;
    code <<= 1;
  }
  return -1;
}
static bool bs_png_tables(BsPngBits *s, BsPngCodes *lit, BsPngCodes *dist) {
  static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
  uint8_t len[320] = {0};
  unsigned nlit = bs_png_bits(s, 5) + 257u, ndist = bs_png_bits(s, 5) + 1u, n = bs_png_bits(s, 4) + 4u;
  if (nlit > 286u || ndist > 30u) return false;
  for (unsigned i = 0; i < n; i++) len[order[i]] = (uint8_t)bs_png_bits(s, 3);
  if (s->ended || !bs_png_codes(lit, len, 19)) return false;
  memset(len, 0, sizeof len);
  for (unsigned i = 0; i < nlit + ndist;) {
    int sym = bs_png_symbol(s, lit);
    if (sym < 0) return false;
    if (sym < 16) {
      len[i++] = (uint8_t)sym;
      continue;
    }
    if (sym == 16 && !i) return false;
    uint8_t v = sym == 16 ? len[i - 1] : 0;
    unsigned rep = sym == 16 ? 3u + bs_png_bits(s, 2) : sym == 17 ? 3u + bs_png_bits(s, 3) : 11u + bs_png_bits(s, 7);
    if (i + rep > nlit + ndist) return false;
    while (rep--) len[i++] = v;
  }
  return !s->ended && len[256] && bs_png_codes(lit, len, nlit) && bs_png_codes(dist, len + nlit, ndist);
}
// The bytes the image data must unpack to: one filter byte and the packed pixels of each row,
// over the seven passes of an interlaced picture. Zero for a header no decoder accepts.
static uint64_t bs_png_need(const uint8_t *head) {
  static const uint8_t x0[7] = {0, 4, 0, 2, 0, 1, 0}, y0[7] = {0, 0, 4, 0, 2, 0, 1};
  static const uint8_t dx[7] = {8, 8, 4, 4, 2, 2, 1}, dy[7] = {8, 8, 8, 4, 4, 2, 2};
  static const uint8_t channels[7] = {1, 0, 3, 1, 2, 0, 4};
  uint64_t w = bs_png_word(head), h = bs_png_word(head + 4), sum = 0;
  if (head[9] > 6u || !channels[head[9]]) return 0;
  uint64_t bits = (uint64_t)head[8] * channels[head[9]];
  if (!head[12]) return h * (1u + (w * bits + 7u) / 8u);
  for (unsigned i = 0; i < 7; i++) {
    uint64_t pw = w > x0[i] ? (w - x0[i] + dx[i] - 1u) / dx[i] : 0;
    uint64_t ph = h > y0[i] ? (h - y0[i] + dy[i] - 1u) / dy[i] : 0;
    if (pw) sum += ph * (1u + (pw * bits + 7u) / 8u);
  }
  return sum;
}
// True when the image data unpacks to all the rows the header promises.
static bool bs_png_data_whole(const uint8_t *data, size_t size) {
  static const uint16_t base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59,
                                    67, 83, 99, 115, 131, 163, 195, 227, 258};
  static const uint8_t extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
  if (size < 33 || memcmp(data + 12, "IHDR", 4)) return false;
  uint64_t need = bs_png_need(data + 16), got = 0;
  BsPngBits s = {.data = data, .size = size};
  if (!need || !bs_png_chunk(&s, 8)) return false;
  uint32_t cmf = bs_png_bits(&s, 8), flg = bs_png_bits(&s, 8);
  if (s.ended || (cmf & 15u) != 8u || (cmf << 8 | flg) % 31u || (flg & 32u)) return false;
  for (bool last = false; !last && got < need;) {
    last = bs_png_bits(&s, 1);
    uint32_t kind = bs_png_bits(&s, 2);
    if (s.ended || kind == 3u) return false;
    if (!kind) {
      bs_png_bits(&s, s.count & 7u);
      uint32_t len = bs_png_bits(&s, 16), inv = bs_png_bits(&s, 16);
      if (s.ended || (len ^ inv) != 0xffffu) return false;
      for (uint32_t i = 0; i < len; i++) bs_png_bits(&s, 8);
      if (s.ended) return false;
      got += len;
      continue;
    }
    BsPngCodes lit, dist;
    if (kind == 1u) {
      uint8_t len[288];
      for (unsigned i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
      bs_png_codes(&lit, len, 288);
      memset(len, 5, 30);
      bs_png_codes(&dist, len, 30);
    } else if (!bs_png_tables(&s, &lit, &dist)) return false;
    for (;;) {
      int sym = bs_png_symbol(&s, &lit);
      if (sym < 0 || s.ended) return false;
      if (sym == 256) break;
      if (sym < 256) {
        got++;
        continue;
      }
      if (sym > 285) return false;
      uint32_t run = base[sym - 257] + bs_png_bits(&s, extra[sym - 257]);
      int far_ = bs_png_symbol(&s, &dist);
      if (far_ < 0 || far_ > 29) return false;
      uint32_t bits = far_ < 4 ? 0u : (uint32_t)far_ / 2u - 1u;
      uint64_t back = far_ < 4 ? (uint64_t)far_ + 1u : ((2u + ((uint64_t)far_ & 1u)) << bits) + 1u;
      back += bs_png_bits(&s, bits);
      if (s.ended || back > got) return false;
      got += run;
    }
  }
  return got >= need;
}
// Checks RGBA pixels that WIC decoded from a PNG, `w` by `h`.
static bool bs_png_decoded_whole(const uint8_t *data, size_t size, const uint8_t *rgba, uint32_t w, uint32_t h) {
  const uint8_t *row = rgba + 4ull * w * (h - 1u);
  for (uint32_t i = 1; i < w; i++)
    if (memcmp(row, row + 4ull * i, 4)) return true;
  return bs_png_data_whole(data, size);
}
#endif
