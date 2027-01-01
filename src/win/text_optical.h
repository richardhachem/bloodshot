// Segoe UI Variable Text at the weight and optical size pkg/ui/win/text_win.c draws, for text.c.
#pragma once

// pkg/ui draws the default sans slots at one of three optical sizes. The Text face is the one the
// family opens with; the others are made from it on first use.
enum { BS_OPTICAL_SMALL, BS_OPTICAL_DISPLAY, BS_OPTICAL_COUNT };

typedef struct BsOptical {
  BsFace sized[BS_OPTICAL_COUNT];
  bool tried[BS_OPTICAL_COUNT];
  bool variable; // the slot holds Segoe UI Variable Text, not a fallback
} BsOptical;
static BsOptical bs_optical[BS_FACE_USER];

// A copy of `face` with one axis moved to `want` (clamped to the font's range), or NULL when the
// font lacks that axis or already sits there.
static IDWriteFontFace *bs_axis_face(IDWriteFontFace *face, DWRITE_FONT_AXIS_TAG axis,
                                     float want) {
  enum { AXES = 32 };
  DWRITE_FONT_AXIS_VALUE at[AXES];
  DWRITE_FONT_AXIS_RANGE range[AXES];
  IDWriteFontFace5 *now = NULL, *moved = NULL;
  IDWriteFontResource *font = NULL;
  if (FAILED(face->lpVtbl->QueryInterface(face, &UI_IID_IDWriteFontFace5, (void **)&now)) || !now)
    return NULL;
  UINT32 n = now->lpVtbl->HasVariations(now) ? now->lpVtbl->GetFontAxisValueCount(now) : 0;
  if (n == 0 || n > AXES || FAILED(now->lpVtbl->GetFontAxisValues(now, at, n)) ||
      FAILED(now->lpVtbl->GetFontResource(now, &font)) || !font)
    goto done;
  UINT32 ranges = font->lpVtbl->GetFontAxisCount(font);
  if (ranges == 0 || ranges > AXES ||
      FAILED(font->lpVtbl->GetFontAxisRanges(font, range, ranges)))
    goto done;
  UINT32 i = 0, r = 0;
  while (i < n && at[i].axisTag != axis) i++;
  while (r < ranges && range[r].axisTag != axis) r++;
  if (i == n || r == ranges || !(range[r].maxValue > range[r].minValue)) goto done;
  want = fminf(fmaxf(want, range[r].minValue), range[r].maxValue);
  if (fabsf(want - at[i].value) < 0.05f) goto done;
  at[i].value = want;
  UINT32 sims = (UINT32)face->lpVtbl->GetSimulations(face);
  if (axis == DWRITE_FONT_AXIS_TAG_WEIGHT) sims &= ~(UINT32)DWRITE_FONT_SIMULATIONS_BOLD;
  if (FAILED(font->lpVtbl->CreateFontFace(font, (DWRITE_FONT_SIMULATIONS)sims, at, n, &moved)))
    moved = NULL;
done:
  bs_dw_release(font);
  bs_dw_release(now);
  return (IDWriteFontFace *)moved;
}

// The default sans face of `slot`: Segoe UI Variable Text on Windows 11, else Segoe UI, else Arial.
static void bs_default_sans(uint32_t slot, DWRITE_FONT_WEIGHT weight) {
  BsFace *f = &bs_faces[slot];
  if (f->set) return;
  if (!bs_family_face(L"Segoe UI Variable Text", weight, DWRITE_FONT_STYLE_NORMAL, f)) {
    bs_default_face(slot, weight, DWRITE_FONT_STYLE_NORMAL, L"Segoe UI", L"Arial");
    return;
  }
  // The family match rounds to a named weight (500 opens Semibold); ask for the exact one.
  IDWriteFontFace *exact = bs_axis_face(f->face, DWRITE_FONT_AXIS_TAG_WEIGHT, (float)weight);
  if (exact) {
    bs_dw_release(f->face);
    f->face = exact;
  }
  bs_optical[slot].variable = true;
}

// The face `slot` is drawn in at `size` points.
static BsFace *bs_optical_face(uint32_t slot, float size) {
  BsFace *text = &bs_faces[slot];
  if (slot >= BS_FACE_USER || !bs_optical[slot].variable || (size >= 12.0f && size < 20.0f))
    return text;
  BsOptical *o = &bs_optical[slot];
  int k = size < 12.0f ? BS_OPTICAL_SMALL : BS_OPTICAL_DISPLAY;
  if (!o->tried[k]) {
    o->tried[k] = true;
    IDWriteFontFace *face = bs_axis_face(text->face, DWRITE_FONT_AXIS_TAG_OPTICAL_SIZE,
                                         k == BS_OPTICAL_SMALL ? 8.0f : 36.0f);
    if (face) {
      o->sized[k] = *text;
      o->sized[k].face = face;
    }
  }
  return o->sized[k].set ? &o->sized[k] : text;
}
