#ifndef GR_WIDGETS_H
#define GR_WIDGETS_H

/* Small pieces panels are built from: section titles, label and value rows, meters and graphs.
   Wherever a measure has a part that is Greedy's, that part is the solid accent and the rest of the
   system the same colour seen through, so Greedy's share reads at a glance everywhere. */

#include "ui/gr_ui.h"

/* A section title across the width; returns the y below it */
float gr_section(GrUi* ui, float x, float y, float w, const wchar_t* title);
/* A label on the left and a value on the right, on one line; returns the y below it */
float gr_row(GrUi* ui, float x, float y, float w, const wchar_t* label, const wchar_t* value);
/* A big value with a smaller note after it, and Greedy's share (may be NULL) at the right edge */
float gr_big_value(GrUi* ui, float x, float y, float w, const wchar_t* value, const wchar_t* note, const wchar_t* greedy);
/* A bar: total and Greedy's part of it, both 0..1 */
void  gr_meter(GrUi* ui, GrRectF r, float total, float greedy);
/* A history graph: n values (oldest first) right-aligned in a frame of `cap` slots, with Greedy's part
   of each (may be NULL) at its foot. max <= 0: scale to the largest value. */
void  gr_graph(GrUi* ui, GrRectF r, const float* total, const float* greedy, int n, int cap, float max);

/* Text formatting */
void  gr_fmt_bytes(wchar_t* out, int cap, double bytes);
void  gr_fmt_rate(wchar_t* out, int cap, double bytes_per_s);
void  gr_fmt_pct(wchar_t* out, int cap, double pct);      /* 0.3%, 12% */
/* A size as a bare number in the unit chosen for `scale` (so 8.4 and 15.4 share GB); returns the unit */
const wchar_t* gr_fmt_size_in(wchar_t* out, int cap, double bytes, double scale);
/* A rate as a bare number; returns its unit */
const wchar_t* gr_fmt_rate_num(wchar_t* out, int cap, double bytes_per_s);

#endif
