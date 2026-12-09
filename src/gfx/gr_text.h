#ifndef GR_TEXT_H
#define GR_TEXT_H

/* Lines of text on the canvas. */

#include "gfx/gr_canvas.h"
#include "gfx/gr_font.h"

/* Draws s with its baseline at y; returns the width. max_w > 0: cut with an ellipsis to fit. */
float gr_text(GrCanvas* c, GrFont* f, float x, float y, const wchar_t* s, GrColor color, float max_w);

#endif
