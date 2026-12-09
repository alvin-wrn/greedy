#ifndef GR_WIDGETS_H
#define GR_WIDGETS_H

/* Small pieces panels are built from: section titles, label and value rows, meters and graphs. */

#include "ui/gr_ui.h"

/* A section title across the width; returns the y below it */
float gr_section(GrUi* ui, float x, float y, float w, const wchar_t* title);
/* A label on the left and a value on the right, on one line; returns the y below it */
float gr_row(GrUi* ui, float x, float y, float w, const wchar_t* label, const wchar_t* value);
/* A big value with a smaller note to its right, and an optional note at the right edge */
float gr_big_value(GrUi* ui, float x, float y, float w, const wchar_t* value, const wchar_t* unit, const wchar_t* right);
void  gr_meter(GrUi* ui, GrRectF r, float frac, GrColor color);
/* A history graph: n values, oldest first, drawn right-aligned in a frame of `cap` slots. A second
   series (may be NULL) is drawn over it as a line. max <= 0: scale to the largest value. */
void  gr_graph(GrUi* ui, GrRectF r, const float* v, int n, int cap, float max, GrColor fill, GrColor top,
               const float* v2, GrColor line2);

/* Text formatting */
void  gr_fmt_bytes(wchar_t* out, int cap, double bytes);
void  gr_fmt_rate(wchar_t* out, int cap, double bytes_per_s);

#endif
