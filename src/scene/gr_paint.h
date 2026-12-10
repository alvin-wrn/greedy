#pragma once
/* Colours and paints apart from any interface: the HSV a colour picker works in, a colour as text, and a
   gradient's stops (placed, added, taken away, and the colour anywhere along it, mixed as the renderer
   mixes them: premultiplied, in the colours' own sRGB values). Colours are 0xAARRGGBB. */
#include "scene/gr_scene.h"

/* Hue 0..360, saturation and value 0..1. A grey keeps the hue it is given back as (h stays as passed in). */
void    gr_color_hsv(GrColor c, float* h, float* s, float* v);
GrColor gr_color_of_hsv(float h, float s, float v, uint8_t alpha);
/* "#RRGGBB" (opaque), "#AARRGGBB", "RGB" or "#RGB", with or without '#'; false if it is none of them */
bool    gr_color_parse(const wchar_t* text, GrColor* out);
void    gr_color_text(GrColor c, wchar_t* out, int cap);      /* "#RRGGBB" when opaque, else "#AARRGGBB" */

/* The colour at t (0..1) along a paint's stops */
GrColor gr_paint_at(const GrPaint* p, float t);
/* A stop added at t, coloured as the gradient is there; its index (-1: full) */
int     gr_paint_add_stop(GrPaint* p, float t);
/* A stop taken away (two at least stay); false if it can't */
bool    gr_paint_remove_stop(GrPaint* p, int i);
/* A stop moved to t, the stops kept in order; its index now */
int     gr_paint_move_stop(GrPaint* p, int i, float t);
/* A solid colour turned into a gradient (its colour to a lighter one) or the first stop's colour kept as solid */
void    gr_paint_kind(GrPaint* p, GrPaintKind kind);
