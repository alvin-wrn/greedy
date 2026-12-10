#ifndef GR_HDR_H
#define GR_HDR_H

/* High dynamic range, as numbers: the transfer functions (sRGB, PQ of SMPTE ST 2084, HLG of ITU-R BT.2100),
   the BT.709 and BT.2020 primaries, half floats, and the tone mapping that fits a picture mastered to one peak
   into a screen of a lower one (the EETF of ITU-R BT.2390, on the brightest channel so hues hold). Light is in
   nits (cd/m2) unless said; scRGB is linear BT.709 with 1.0 = 80 nits. The GPU passes do the same sums;
   these are their reference. */

#include "base/gr_base.h"

#define GR_SCRGB_NITS   80.0f       /* scRGB 1.0 */
#define GR_HDR_REF_NITS 203.0f      /* HDR reference (graphics) white, ITU-R BT.2408 */
/* Where an HDR picture is fitted on an SDR screen: its reference white lands near 75% of the signal, as
   BT.2408 places graphics white, and highlights roll off up to the screen's white */
#define GR_HDR_SDR_FIT_NITS 400.0f

float gr_srgb_to_linear(float v);
float gr_linear_to_srgb(float v);
float gr_pq_encode(float nits);     /* 0..10000 nits to the PQ signal 0..1 */
float gr_pq_decode(float signal);
float gr_hlg_oetf(float scene);     /* scene light 0..1 to the HLG signal */
float gr_hlg_inverse(float signal);

/* BT.2390's EETF on a PQ signal: a picture mastered up to src_peak shown on a screen whose peak is dst_peak.
   Below the knee it is untouched; above, a spline rolls it into dst_peak. Nothing changes when dst >= src. */
float gr_eetf(float signal, float src_peak, float dst_peak);
/* The same on a colour in nits, through its brightest channel so the ratios (the hue) hold */
void  gr_tonemap_rgb(float rgb[3], float src_peak, float dst_peak);
/* An HDR colour in nits as an SDR screen shows it: tone mapped into GR_HDR_SDR_FIT_NITS, then sRGB 0..1 */
void  gr_hdr_to_sdr(const float nits[3], float src_peak, float out[3]);

void  gr_bt2020_to_bt709(const float in[3], float out[3]);     /* linear light */
void  gr_bt709_to_bt2020(const float in[3], float out[3]);

uint16_t gr_half_from(float f);
float    gr_half_to(uint16_t h);

#endif
