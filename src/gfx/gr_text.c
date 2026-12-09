#include "gfx/gr_text.h"
#include <math.h>
#include <wchar.h>

static float draw_run(GrCanvas* c, GrFont* f, float x, float y, const wchar_t* s, int n, GrColor color) {
    const float x0 = x;
    const int by = (int)floorf(y + 0.5f);
    for (int i = 0; i < n;) {
        uint32_t cp = s[i++];
        if (cp >= 0xD800 && cp < 0xDC00 && i < n && s[i] >= 0xDC00 && s[i] < 0xE000)
            cp = 0x10000u + ((cp - 0xD800u) << 10) + ((uint32_t)s[i++] - 0xDC00u);
        GrGlyph g;
        if (!gr_font_glyph(f, cp, x, &g)) continue;
        if (!g.empty) gr_canvas_mask(c, (int)floorf(x) + g.left, by + g.top, g.slot, color);
        x += g.advance;
    }
    return x - x0;
}

float gr_text(GrCanvas* c, GrFont* f, float x, float y, const wchar_t* s, GrColor color, float max_w) {
    if (!f || !s) return 0.0f;
    int n = (int)wcslen(s);
    float w = gr_font_width(f, s, n);
    if (max_w <= 0.0f || w <= max_w) return draw_run(c, f, x, y, s, n, color);
    const float ell = gr_font_width(f, L"\x2026", 1);
    while (n > 0 && gr_font_width(f, s, n) + ell > max_w) n--;
    float d = draw_run(c, f, x, y, s, n, color);
    return d + draw_run(c, f, x + d, y, L"\x2026", 1, color);
}
