#ifndef GR_GRADEUI_H
#define GR_GRADEUI_H

/* The Preview's colour tools, as tabs beside the source's name: Picture (clean), Curves (tone: luma and each
   channel), Hue (hue against hue, saturation and luma), Levels (with saturation) and Scopes (waveform, RGB
   parade, vectorscope, histogram). What is edited is the source's grade in the production (scene/gr_grade):
   the Preview only shows it and edits it, the source keeps it. The picture is graded on the card (gfx/
   gr_gradepass); the histograms behind the curves and the scopes come from a small copy read back from it.
   Hit ids are gr_id(kind, i) with kinds from 0x40 up, so the Preview hands those over. */

#include "media/gr_preview.h"
#include "ui/gr_panel.h"
#include "ui/gr_ui.h"

typedef struct GrGradeUi GrGradeUi;

GrGradeUi* gr_gradeui_create(void);
void       gr_gradeui_destroy(GrGradeUi* g);
void       gr_gradeui_lost(GrGradeUi* g);                     /* the drawing device is gone */
bool       gr_gradeui_owns(uint32_t id);                       /* a hit id of these tools */
bool       gr_gradeui_fitted(const GrGradeUi* g);              /* a tool shows: the picture is fitted, not zoomed */

/* In a panel of its own (Processors): no clean-picture tab, and the tools get an area beside the
   picture instead of lying over it. layout_docked gives the picture's place in body, the tabs go in tabs_rect. */
void       gr_gradeui_dock(GrGradeUi* g);
void       gr_gradeui_signal(GrGradeUi* g, bool hdr, float peak_nits);   /* what the picture given is, when it isn't the Preview's */
GrRectF    gr_gradeui_layout_docked(GrGradeUi* g, GrUi* ui, GrRectF body);
GrRectF    gr_gradeui_tabs_rect(const GrGradeUi* g);
/* The tabs' width, and the tabs drawn in r (the Preview's bar) */
float      gr_gradeui_tabs_width(GrGradeUi* g, GrUi* ui);
void       gr_gradeui_tabs(GrGradeUi* g, GrUi* ui, GrPanel* p, GrRectF r);
/* Where the picture goes in the stage: the rest is the tools' (their strip, levels' bands, a scope) */
GrRectF    gr_gradeui_layout(GrGradeUi* g, GrUi* ui, GrRectF stage);
/* The picture to show: `in` graded for this source (or `in` itself when its grade does nothing). frame: changes
   with each new picture; scale: screen pixels per picture pixel, so it is graded only as large as it shows */
ID3D11ShaderResourceView* gr_gradeui_picture(GrGradeUi* g, GrUi* ui, const GrPreviewSource* s, ID3D11ShaderResourceView* in,
                                             int w, int h, uint64_t frame, float scale);
/* The tools, once the picture is drawn fitted at `shown` */
void       gr_gradeui_draw(GrGradeUi* g, GrUi* ui, GrPanel* p, GrRectF shown);

void       gr_gradeui_press(GrGradeUi* g, GrPanel* p, uint32_t id, float x, float y, int clicks, bool ctrl);
void       gr_gradeui_drag(GrGradeUi* g, GrPanel* p, uint32_t id, float x, float y);
void       gr_gradeui_release(GrGradeUi* g);
bool       gr_gradeui_move(GrGradeUi* g, float x, float y, bool inside);   /* true: its readout changed */
bool       gr_gradeui_key(GrGradeUi* g, GrPanel* p, UINT vk);

#endif
