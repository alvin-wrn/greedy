#ifndef GR_POPUP_H
#define GR_POPUP_H

/* Two pieces every panel can use so that nothing ever overlaps, whatever the size of its container:

   - A popup list, opened from a button inside a panel (an "Add" menu, the "more" button of a bar that has
     run out of room, a choice of layouts). Drawn last by the panel, kept inside the panel's body (scrolling
     with the wheel when it is taller), closed by a choice, Esc or a click elsewhere. Items may have a
     section heading, a detail on the right and a tooltip; disabled ones show but can't be chosen.
   - A bar fit: groups of controls laid left to right (some pinned to the right end) at their widths; when
     the space runs out the lowest-priority groups leave the bar, to be offered in the popup behind a "more"
     button instead of being squeezed or drawn over each other. */

#include "ui/gr_controls.h"

typedef struct GrPopItem {
    wchar_t  label[64];
    wchar_t  detail[48];                /* faint, on the right; may be empty */
    wchar_t  tip[200];
    int      cmd;                       /* what the panel does with it; < 0: a section heading */
    GrIconId icon;                      /* GR_ICON_COUNT: none */
    bool     enabled, checked;
} GrPopItem;

typedef struct GrPopup {
    bool      open;
    uint32_t  kind;                     /* hit ids: gr_id(kind, item) */
    GrRectF   anchor;                   /* opened under this */
    int       owner;                    /* what opened it, for the panel */
    GR_VEC(GrPopItem) items;
    float     scroll, content, view;
    GrRectF   r;                        /* where it was drawn */
} GrPopup;

void  gr_popup_open(GrPopup* m, uint32_t kind, GrRectF anchor, int owner);   /* emptied: add the items next */
GrPopItem* gr_popup_add(GrPopup* m, const wchar_t* label, int cmd, bool enabled);
void  gr_popup_heading(GrPopup* m, const wchar_t* label);
void  gr_popup_close(GrPopup* m);
void  gr_popup_free(GrPopup* m);
/* Drawn last in the panel's draw: records a hit for each item and one covering the body (a click there
   closes it) */
void  gr_popup_draw(GrPopup* m, GrUi* ui, GrPanel* p, GrRectF body);
/* A press on a hit of the popup's kind or the cover: returns the command chosen (closing it), -1 for none.
   true in *mine when the press was the popup's (the panel does nothing else with it). */
int   gr_popup_press(GrPopup* m, uint32_t id, bool* mine);
bool  gr_popup_wheel(GrPopup* m, float x, float y, float dy);
bool  gr_popup_key(GrPopup* m, UINT vk);                       /* Esc closes */

/* ---- Bars that fit ---- */
typedef struct GrBarGroup {
    float w;                            /* its width at full size */
    int   prio;                         /* higher stays longer */
    bool  right;                        /* pinned to the right end */
    bool  flex;                         /* takes what is left (a T-bar, a field): at least w */
    GrRectF r;                          /* out: where it goes (w 0: it left the bar) */
} GrBarGroup;
/* Lays the groups across [x0, x1] at height h from y with gap between them. When they don't all fit, the
   lowest priority ones leave first and room for a "more" button of more_w is kept: true then, and *more
   is where it goes. */
bool  gr_bar_fit(GrBarGroup* g, int n, float x0, float x1, float y, float h, float gap, float more_w, GrRectF* more);

#endif
