#ifndef GR_GRADE_H
#define GR_GRADE_H

/* How a source's picture is processed, from its raw signal, before anything composes it: levels, tone curves
   (master and per channel) and hue curves, each made of points placed freely. It lives on the source, so a
   camera graded once is graded in every scene that shows it and on the program; the Preview is only where
   it is edited.
   Curves go through their points smoothly without overshooting them (monotone cubic, Fritsch-Carlson), so
   a curve never swings past where it was put. Hue curves run around the colour wheel: their axis is the
   hue angle of the picture (as in YCbCr, starting at red), unwrapped, and it wraps at the ends, so a point
   near one end bends the curve at the other.
   On the card the whole grade is six 1D tables (gr_grade_luts): three per channel tables with the levels,
   master and channel curves folded in, and the three hue curves. */

#include "base/gr_base.h"

#define GR_CURVE_PTS 32
#define GR_LUT_N     1024
#define GR_LUT_ROWS  6

typedef enum GrCurveId {
    GR_CURVE_MASTER, GR_CURVE_R, GR_CURVE_G, GR_CURVE_B,      /* tone: input to output, 0..1 */
    GR_CURVE_HUE_HUE, GR_CURVE_HUE_SAT, GR_CURVE_HUE_LUMA,    /* by hue: 0.5 leaves it as it is */
    GR_CURVES
} GrCurveId;

typedef struct GrCurve {
    int   n;                                    /* 0: neutral */
    float x[GR_CURVE_PTS], y[GR_CURVE_PTS];     /* sorted by x; hue curves: x in [0, 1) */
} GrCurve;

typedef struct GrLevels {
    bool    on;                                 /* off: the raw picture (bypass) */
    float   in_black, in_white, gamma;          /* levels: the input range and its midtone */
    float   out_black, out_white;
    float   saturation;                         /* all of it, 1 = as it is */
    float   wb_r, wb_g, wb_b;                   /* white balance: gains in linear light, first of all; 1 = as it is */
} GrLevels;

typedef struct GrGrade {
    GrLevels lv;
    GrCurve  curve[GR_CURVES];
} GrGrade;

void  gr_levels_default(GrLevels* l);

void  gr_grade_default(GrGrade* g);
bool  gr_grade_neutral(const GrGrade* g);       /* changes nothing: no pass needed */
bool  gr_grade_hue_active(const GrGrade* g);    /* any hue curve or the saturation: the hue part of the pass runs */
static inline bool gr_curve_periodic(int id) { return id >= GR_CURVE_HUE_HUE; }

float gr_curve_eval(const GrCurve* c, bool periodic, float x);
/* Editing, keeping the points in order. add: the index it took (-1: full). move: its index after (a point
   never passes its neighbours). A tone curve given its first point gets its two ends with it; a hue
   curve has only the points put on it, each changing the colours around it (a sixth of the wheel to each
   side, where there is no other point) and leaving the rest alone. */
int   gr_curve_add(GrCurve* c, bool periodic, float x, float y);
int   gr_curve_move(GrCurve* c, bool periodic, int i, float x, float y);
void  gr_curve_remove(GrCurve* c, bool periodic, int i);

/* The six tables: rows 0..2 red, green, blue output for each input; rows 3..5 hue shift (turns, + 0.5),
   saturation (x 2), luma (+ 0.5) for each hue */
void  gr_grade_luts(const GrGrade* g, float* out);
/* The same for a picture whose signal is PQ (HDR): the curves and levels act on the PQ signal, as HDR grading
   does, and the white balance's gains are applied to its light */
void  gr_grade_luts_pq(const GrGrade* g, float* out);

/* White balance from a colour that should be neutral (a grey card, a white wall), as the picture has it
   (0..1, sRGB-encoded): the gains, in linear light, that make it grey of the same luminance. False when it
   is too dark or too saturated to stand for neutral (a channel near black). */
bool  gr_balance_from(const float rgb[3], float gains[3]);
bool  gr_balance_from_light(const float lin[3], float gains[3]);   /* from linear light (any scale) */
/* The gains read as a colour temperature shift and a tint: how far toward blue (+) or amber (-), toward
   magenta (+) or green (-), in stops; for a readout */
void  gr_balance_describe(const float gains[3], float* temp, float* tint);
float gr_srgb_decode(float v);
float gr_srgb_encode(float v);

/* The hue of a colour as the pass sees it (0..1 from red), its chroma and its luma (Rec. 709); and back */
float gr_hue_of(float r, float g, float b, float* chroma, float* luma);
void  gr_hue_color(float hue, float chroma, float luma, float rgb[3]);

#endif
