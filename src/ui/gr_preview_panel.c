#include "ui/gr_preview_panel.h"
#include "base/gr_events.h"
#include "media/gr_preview.h"
#include "ui/gr_buswire.h"
#include "ui/gr_controls.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct View {
    GrPanel         panel;
    GrPreviewSource src;
    GrRectF         stage, bar;
    int             sub, sub_meter;
    bool            watching, bus_watch;
    GrBusWire       wire;                   /* experimental */
} View;

static View* view_of(GrPanel* p) { return (View*)p->ctx; }

/* What it keeps going while it can be seen: pictures, and the bus' levels when it shows a bus */
static void follow(View* v) {
    const bool on = v->panel.shown;
    if (on != v->watching) { v->watching = on; gr_preview_watch(on); }
    const bool bus = on && v->src.kind == GR_PREVIEW_BUS;
    if (bus != v->bus_watch) { v->bus_watch = bus; gr_buses_watch(bus); }
}

static void on_preview(void* ctx, const GrEvent* e) {
    View* v = (View*)ctx;
    if (e->a == GR_PREVIEW_SOURCE) {
        gr_preview_get(&v->src);
        if (v->src.kind == GR_PREVIEW_BUS) gr_buswire_update(&v->wire, (uint32_t)v->src.ext);
        follow(v);
        gr_panel_damage_all(&v->panel);
    } else {
        gr_panel_damage(&v->panel, v->stage);
        gr_panel_damage(&v->panel, v->bar);                 /* its numbers */
    }
}

static void on_meter(void* ctx, const GrEvent* e) {
    (void)e;
    View* v = (View*)ctx;
    if (!v->bus_watch) return;
    gr_buswire_update(&v->wire, (uint32_t)v->src.ext);
    gr_panel_damage(&v->panel, v->stage);
    gr_panel_damage(&v->panel, v->bar);
}

static void centered(GrUi* ui, GrRectF r, const wchar_t* big, const wchar_t* small) {
    GrCanvas* c = ui->canvas;
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 600, 14.0f * ui->scale);
    GrFont* s = gr_font_get(ui->fonts, GR_FONT_UI, 400, GR_LABEL_PX * ui->scale);
    if (!f || !s) return;
    const float cy = r.y + r.h * 0.5f;
    if (big) {
        const float w = fminf(gr_font_width(f, big, -1), r.w - gr_px(ui, 24.0f));
        gr_text(c, f, roundf(r.x + (r.w - w) * 0.5f), roundf(cy - gr_px(ui, 4.0f)), big, GR_C_TEXT_DIM, r.w - gr_px(ui, 24.0f));
    }
    if (small) {
        const float w = fminf(gr_font_width(s, small, -1), r.w - gr_px(ui, 24.0f));
        gr_text(c, s, roundf(r.x + (r.w - w) * 0.5f), roundf(cy + gr_px(ui, big ? 18.0f : 4.0f)), small, GR_C_TEXT_FAINT, r.w - gr_px(ui, 24.0f));
    }
}

static void draw(GrPanel* p, GrUi* ui, GrRectF body) {
    View* v = view_of(p);
    GrCanvas* c = ui->canvas;
    follow(v);
    GrResInfo ri;                                       /* its name and description as they are now */
    if (v->src.res && gr_res_get(v->src.res, &ri)) {
        wcsncpy(v->src.name, ri.name, 127);
        wcsncpy(v->src.detail, ri.detail, 127);
    }
    const float bar_h = gr_px(ui, 30.0f), pad = gr_px(ui, GR_PAD);
    const GrRectF bar = { body.x, body.y, body.w, bar_h };
    v->bar = bar;
    v->stage = (GrRectF){ body.x, body.y + bar_h, body.w, fmaxf(0.0f, body.h - bar_h) };
    GrFont* f = gr_font_get(ui->fonts, GR_FONT_UI, 600, GR_LABEL_PX * ui->scale);
    GrFont* small = gr_font_get(ui->fonts, GR_FONT_UI, 400, 11.0f * ui->scale);
    if (!f || !small) return;

    /* The picture first: it may make the stats it is described with */
    int pw = 0, ph = 0;
    ID3D11ShaderResourceView* srv = NULL;
    if (v->src.kind == GR_PREVIEW_SCREEN || v->src.kind == GR_PREVIEW_IMAGE) srv = gr_preview_picture(ui->dev, &pw, &ph);
    GrPreviewStats st;
    gr_preview_stats(&st);

    /* What it is, and how it arrives */
    if (gr_canvas_visible(c, bar)) {
        gr_canvas_rect(c, (GrRectF){ bar.x, bar.y + bar.h - fmaxf(1.0f, gr_px(ui, 1.0f)), bar.w, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_C_LINE, 0.0f);
        wchar_t right[128] = L"";
        if (st.status[0]) swprintf(right, 128, L"%ls", st.status);
        else if (srv && v->src.kind == GR_PREVIEW_SCREEN) swprintf(right, 128, L"%d \x00D7 %d \x00B7 %.0f fps \x00B7 %ls", pw, ph, st.fps, st.on_card ? L"on the card" : L"through memory");
        else if (srv) swprintf(right, 128, L"%d \x00D7 %d", pw, ph);
        else if (v->src.kind == GR_PREVIEW_BUS && v->wire.have) swprintf(right, 128, L"%u in \x00B7 %u out \x00B7 %d program%ls", v->wire.info.cfg.in_ch, v->wire.info.cfg.out_ch, v->wire.nprogs, v->wire.nprogs == 1 ? L"" : L"s");
        const float rw = right[0] ? fminf(gr_font_width(small, right, -1), bar.w * 0.55f) : 0.0f;
        const float base = roundf(bar.y + bar.h * 0.5f + gr_font_cap(f) * 0.5f);
        const wchar_t* name = v->src.kind == GR_PREVIEW_NONE ? L"Nothing to preview" : v->src.name;
        const float nw = gr_text(c, f, bar.x + pad, base, name, v->src.kind == GR_PREVIEW_NONE ? GR_C_TEXT_FAINT : GR_C_TEXT, bar.w - 2.0f * pad - rw - gr_px(ui, 12.0f));
        if (v->src.detail[0]) gr_text(c, small, bar.x + pad + nw + gr_px(ui, 8.0f), base, v->src.detail, GR_C_TEXT_FAINT, bar.w - 3.0f * pad - nw - rw - gr_px(ui, 12.0f));
        if (right[0]) gr_text(c, small, bar.x + bar.w - pad - rw, base, right, st.status[0] ? GR_C_WARN : GR_C_TEXT_FAINT, rw);
    }

    const GrRectF s = v->stage;
    if (!gr_canvas_visible(c, s)) return;
    gr_canvas_rect(c, s, GR_RGB(0x0B0B0E), 0.0f);
    const GrRectI outer = gr_canvas_clip_push(c, gr_recti_of(s));
    switch (v->src.kind) {
        case GR_PREVIEW_SCREEN:
        case GR_PREVIEW_IMAGE:
            if (srv && pw > 0 && ph > 0) {
                /* Fitted whole, centered, on whole pixels */
                const float k = fminf(s.w / (float)pw, s.h / (float)ph);
                const float w = roundf((float)pw * k), h = roundf((float)ph * k);
                gr_canvas_image(c, (GrRectF){ roundf(s.x + (s.w - w) * 0.5f), roundf(s.y + (s.h - h) * 0.5f), w, h }, srv, (GrRectF){ 0.0f, 0.0f, 1.0f, 1.0f }, 1.0f);
            } else {
                centered(ui, s, NULL, st.status[0] ? st.status : v->src.kind == GR_PREVIEW_SCREEN ? L"Waiting for the screen\x2026" : L"Reading the image\x2026");
            }
            break;
        case GR_PREVIEW_BUS:
            gr_buswire_draw(&v->wire, ui, s);
            if (!v->wire.have) centered(ui, s, L"This bus is gone", NULL);
            break;
        case GR_PREVIEW_OTHER:
            centered(ui, s, v->src.name, L"No preview for this kind of source yet");
            break;
        default:
            centered(ui, s, NULL, L"Double-click a screen, an image or a bus to see it here");
            break;
    }
    gr_canvas_clip(c, outer);
}

static void visible(GrPanel* p, bool on) {
    (void)on;
    View* v = view_of(p);
    follow(v);
    if (on) gr_panel_damage_all(p);
}

GrPanel* gr_preview_panel_create(void) {
    View* v = (View*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->panel.id = "preview";
    v->panel.title = L"Preview";
    v->panel.ctx = v;
    v->panel.draw = draw;
    v->panel.visible = visible;
    gr_preview_get(&v->src);
    v->sub = gr_event_subscribe(gr_preview_topic(), on_preview, v);
    v->sub_meter = gr_event_subscribe(gr_buses_topic(), on_meter, v);
    return &v->panel;
}

void gr_preview_panel_destroy(GrPanel* p) {
    if (!p) return;
    View* v = view_of(p);
    gr_event_unsubscribe(v->sub);
    gr_event_unsubscribe(v->sub_meter);
    if (v->watching) gr_preview_watch(false);
    if (v->bus_watch) gr_buses_watch(false);
    gr_panel_free(p);
    free(v);
}
