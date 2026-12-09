/* Builds greedy.ico from the logo in the code (ui/gr_icons.c), with the same rasteriser the app uses,
   so the icon and the title bar always match. Sizes for every scale of Windows' icons.
   Usage: gr_mkicon out.ico */

#include "ui/gr_icons.h"
#include "ui/gr_theme.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put16(FILE* f, unsigned v) { fputc((int)(v & 255u), f); fputc((int)((v >> 8) & 255u), f); }
static void put32(FILE* f, unsigned v) { put16(f, v & 0xFFFFu); put16(f, v >> 16); }

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: gr_mkicon out.ico\n"); return 2; }
    static const int sizes[] = { 16, 20, 24, 32, 40, 48, 64, 96, 128, 256 };
    enum { N = (int)(sizeof sizes / sizeof sizes[0]) };
    FILE* f = fopen(argv[1], "wb");
    if (!f) { fprintf(stderr, "cannot write %s\n", argv[1]); return 1; }
    const GrSvg* logo = gr_icon_svg(GR_ICON_LOGO);
    const unsigned rgb = GR_C_ACCENT & 0xFFFFFFu;
    unsigned offset = 6u + 16u * N;
    unsigned bytes[N];
    for (int i = 0; i < N; ++i) {
        int s = sizes[i];
        unsigned mask_row = (unsigned)(((s + 31) / 32) * 4);
        bytes[i] = 40u + (unsigned)(s * s * 4) + mask_row * (unsigned)s;
    }
    put16(f, 0); put16(f, 1); put16(f, N);
    for (int i = 0; i < N; ++i) {
        int s = sizes[i];
        fputc(s >= 256 ? 0 : s, f); fputc(s >= 256 ? 0 : s, f); fputc(0, f); fputc(0, f);
        put16(f, 1); put16(f, 32); put32(f, bytes[i]); put32(f, offset);
        offset += bytes[i];
    }
    for (int i = 0; i < N; ++i) {
        int s = sizes[i];
        uint8_t* cov = (uint8_t*)malloc((size_t)s * (size_t)s);
        if (!cov || !gr_svg_raster(logo, s, s, 0.0f, cov)) { fprintf(stderr, "raster failed\n"); return 1; }
        put32(f, 40); put32(f, (unsigned)s); put32(f, (unsigned)(s * 2)); put16(f, 1); put16(f, 32);
        put32(f, 0); put32(f, (unsigned)(s * s * 4)); put32(f, 0); put32(f, 0); put32(f, 0); put32(f, 0);
        for (int y = s - 1; y >= 0; --y)                 /* bottom-up, BGRA, not premultiplied */
            for (int x = 0; x < s; ++x) {
                uint8_t a = cov[y * s + x];
                fputc((int)(rgb & 255u), f); fputc((int)((rgb >> 8) & 255u), f); fputc((int)((rgb >> 16) & 255u), f);
                fputc(a, f);
            }
        unsigned mask_row = (unsigned)(((s + 31) / 32) * 4);
        for (int y = 0; y < s; ++y) for (unsigned k = 0; k < mask_row; ++k) fputc(0, f);
        free(cov);
    }
    fclose(f);
    return 0;
}
