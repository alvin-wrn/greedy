#ifndef GR_ANIM_H
#define GR_ANIM_H

/* Values that glide to a target. A frame is drawn only while something is still moving. */

#include "base/gr_base.h"

/* Moves *v toward target at a speed that takes `seconds` for the whole 0..1 range. True: still moving. */
static inline bool gr_anim_to(float* v, float target, float dt, float seconds) {
    if (*v == target) return false;
    float step = seconds > 0.0f ? dt / seconds : 1.0f;
    if (*v < target) { *v += step; if (*v > target) *v = target; }
    else             { *v -= step; if (*v < target) *v = target; }
    return *v != target;
}

/* Ease out: fast first, gentle at the end */
static inline float gr_ease(float t) { t = GR_CLAMP(t, 0.0f, 1.0f); return 1.0f - (1.0f - t) * (1.0f - t); }

#endif
