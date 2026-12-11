#include "ui/gr_mixer_panel.h"
#include "base/gr_cmd.h"
#include "base/gr_events.h"
#include "base/gr_res.h"
#include "base/gr_select.h"
#include "media/gr_preview.h"
#include "scene/gr_sound.h"
#include "scene/gr_studio.h"
#include "ui/gr_controls.h"
#include "ui/gr_popup.h"
#include "ui/gr_rename.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* Hit kinds: index = the strip's place (the master's controls use MASTER_IX) */
enum { K_FADER = 1, K_PAN, K_MUTE, K_SOLO, K_AFV, K_FX, K_PLAY, K_STRIP, K_OUTPICK, K_MONPICK, K_MONLVL, K_DIM, K_CEIL, K_RESET, K_HSCROLL, K_POP, K_TIP, K_NAME };
#define MASTER_IX 0xFFFF
enum { POP_OUT = 1, POP_MON, POP_STRIP };
enum { CMD_RENAME, CMD_MUTE, CMD_SOLO, CMD_AFV, CMD_ZERO, CMD_CENTRE, CMD_FX, CMD_REMOVE };

typedef struct Disp { GrObjId src; float pre, l, r; } Disp;      /* the bars, falling 20 dB a second */

typedef struct Mixer {
    GrPanel   panel;
    int       sub_studio, sub_sound, sub_sel;
    GrScroll  hs;                            /* strips across: pos is pixels scrolled sideways */
    GrRectF   strips;                        /* where the strips are */
    Disp      disp[GR_MIX_MAX];
    float     prog_l, prog_r, mon_l, mon_r;
    double    disp_ms;
    GrObjId   ids[GR_MIX_MAX];               /* the strips, in order */
    int       n;
    GrRectF   fader_r[GR_MIX_MAX + 1];       /* each fader's track (the master's last) */
    /* Dragging */
    uint32_t  drag;
    float     drag_x, drag_y, drag_v;
    GrPopup   pop;
    int       pop_what;
    GrResInfo outs[32];
    int       nouts;
    GrRename  ren;
    GrObjId   sel;                           /* the strip that is Greedy's selection */
} Mixer;

static Mixer* of(GrPanel* p) { return (Mixer*)p->ctx; }
static GrFont* font(GrUi* ui, int weight, float px) { return gr_font_get(ui->fonts, GR_FONT_UI, weight, px * ui->scale); }

/* ---- The fader's scale: closed at the foot, 0 dB at four fifths, +12 at the top ------------------------ */

static const float kPos[] = { 0.0f, 0.06f, 0.18f, 0.30f, 0.42f, 0.55f, 0.68f, 0.80f, 0.90f, 1.0f };
static const float kDb[]  = { -90.0f, -60.0f, -40.0f, -30.0f, -20.0f, -12.0f, -6.0f, 0.0f, 6.0f, 12.0f };

static float db_to_pos(float db) {
    if (db <= kDb[0]) return 0.0f;
    for (size_t i = 1; i < GR_COUNT(kDb); ++i)
        if (db <= kDb[i]) return kPos[i - 1] + (kPos[i] - kPos[i - 1]) * (db - kDb[i - 1]) / (kDb[i] - kDb[i - 1]);
    return 1.0f;
}

static float pos_to_db(float p) {
    if (p <= 0.0f) return -90.0f;
    for (size_t i = 1; i < GR_COUNT(kPos); ++i)
        if (p <= kPos[i]) return kDb[i - 1] + (kDb[i] - kDb[i - 1]) * (p - kPos[i - 1]) / (kPos[i] - kPos[i - 1]);
    return 12.0f;
}

static void fmt_db(float db, wchar_t* out, int cap) {
    if (db <= -89.95f) swprintf(out, (size_t)cap, L"-\x221E");
    else swprintf(out, (size_t)cap, L"%+.1f", db);
}

/* ---- The model ----------------------------------------------------------------------------------------- */

static void list(Mixer* v) {
    GrProduction* P = gr_studio();
    v->n = 0;
    for (size_t i = 0; i < P->sources.count && v->n < GR_MIX_MAX; ++i)
        if (gr_sound_has(&P->sources.items[i])) v->ids[v->n++] = P->sources.items[i].id;
}

static void set_prop(GrObjId id, const char* prop, const wchar_t* text) {
    GrProduction* P = gr_studio();
    GrSource* s = gr_src_get(P, id);
    const GrProp* pr = gr_prop_find(GR_OBJ_SOURCE, prop);
    if (s && pr) gr_prop_set(P, GR_OBJ_SOURCE, s, pr, text);
}

static void set_num(GrObjId id, const char* prop, float x) { wchar_t t[32]; swprintf(t, 32, L"%.6g", x); set_prop(id, prop, t); }

static Disp* disp_of(Mixer* v, GrObjId id) {
    for (int i = 0; i < GR_MIX_MAX; ++i) if (v->disp[i].src == id) return &v->disp[i];
    for (int i = 0; i < GR_MIX_MAX; ++i) if (!v->disp[i].src) { v->disp[i] = (Disp){ id, -90.0f, -90.0f, -90.0f }; return &v->disp[i]; }
    return &v->disp[0];
}

/* ---- Drawing ------------------------------------------------------------------------------------------- */

/* A vertical meter from -60 dBFS to 0: green, amber over -18, red over -3 */
static void meter(GrUi* ui, GrRectF r, float db) {
    GrCanvas* c = ui->canvas;
    gr_canvas_rect(c, r, GR_C_TRACK, 0.0f);
    const float n = GR_CLAMP((db + 60.0f) / 60.0f, 0.0f, 1.0f);
    if (n <= 0.0f) return;
    const float y18 = r.y + r.h * (18.0f / 60.0f), y3 = r.y + r.h * (3.0f / 60.0f), top = r.y + r.h * (1.0f - n);
    const float bot = r.y + r.h;
    gr_canvas_rect(c, (GrRectF){ r.x, fmaxf(top, y18), r.w, bot - fmaxf(top, y18) }, GR_C_OK, 0.0f);
    if (top < y18) gr_canvas_rect(c, (GrRectF){ r.x, fmaxf(top, y3), r.w, y18 - fmaxf(top, y3) }, GR_C_WARN, 0.0f);
    if (top < y3) gr_canvas_rect(c, (GrRectF){ r.x, top, r.w, y3 - top }, GR_C_CLOSE, 0.0f);
}

/* The fader: a track with a scale, a cap where it stands */
static void fader(Mixer* v, GrUi* ui, uint32_t id, GrRectF tr, float db, int ix) {
    GrCanvas* c = ui->canvas;
    GrPanel* p = &v->panel;
    const bool hot = p->hot == id || v->drag == id;
    gr_canvas_rect(c, (GrRectF){ roundf(tr.x + tr.w * 0.5f - gr_px(ui, 2.0f)), tr.y, gr_px(ui, 4.0f), tr.h }, GR_C_TRACK, gr_px(ui, 2.0f));
    const float y0 = tr.y + tr.h * (1.0f - db_to_pos(0.0f));
    gr_canvas_rect(c, (GrRectF){ tr.x, roundf(y0), tr.w, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_RGBA(0xFFFFFF, 0x30), 0.0f);
    const float y = tr.y + tr.h * (1.0f - db_to_pos(db)), ch = gr_px(ui, 14.0f), cw = tr.w;
    gr_canvas_frame(c, (GrRectF){ tr.x, roundf(y - ch * 0.5f), cw, ch }, hot ? GR_C_ACCENT_HI : GR_C_ACCENT, gr_px(ui, 3.0f), fmaxf(1.0f, gr_px(ui, 1.0f)), GR_RGBA(0xFFFFFF, 0x50));
    gr_canvas_rect(c, (GrRectF){ tr.x + gr_px(ui, 3.0f), roundf(y), cw - gr_px(ui, 6.0f), fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_RGB(0xFFFFFF), 0.0f);
    gr_hit_add(p, id, (GrRectF){ tr.x - gr_px(ui, 4.0f), tr.y - ch * 0.5f, tr.w + gr_px(ui, 8.0f), tr.h + ch }, GR_CURSOR_SIZENS);
    if (ix >= 0 && ix <= GR_MIX_MAX) v->fader_r[ix] = tr;
}

static void scale_marks(GrUi* ui, GrRectF tr, float x) {
    GrFont* f = font(ui, 400, 8.5f);
    static const float marks[] = { 12, 6, 0, -6, -12, -20, -30, -40, -60 };
    for (size_t i = 0; i < GR_COUNT(marks); ++i) {
        const float y = tr.y + tr.h * (1.0f - db_to_pos(marks[i]));
        wchar_t t[8];
        swprintf(t, 8, L"%.0f", fabsf(marks[i]));
        gr_text(ui->canvas, f, roundf(x - gr_font_width(f, t, -1)), roundf(y + gr_font_cap(f) * 0.5f), t, GR_C_TEXT_FAINT, 0.0f);
    }
}

/* A small square toggle: a letter, lit in its colour when on */
static void toggle(GrUi* ui, GrPanel* p, uint32_t id, GrRectF r, const wchar_t* label, bool on, GrColor lit, const wchar_t* tip) {
    GrCanvas* c = ui->canvas;
    const bool hot = p->hot == id;
    gr_canvas_frame(c, r, on ? lit : (hot ? GR_C_HOVER : GR_C_FIELD), gr_px(ui, 3.0f), fmaxf(1.0f, gr_px(ui, 1.0f)), on ? lit : GR_C_FIELD_LINE);
    GrFont* f = font(ui, 700, 10.0f);
    const float w = gr_font_width(f, label, -1);
    gr_text(c, f, roundf(r.x + (r.w - w) * 0.5f), roundf(r.y + (r.h + gr_font_cap(f)) * 0.5f), label, on ? GR_RGB(0x101014) : GR_C_TEXT_DIM, r.w);
    gr_hit_add(p, id, r, GR_CURSOR_HAND);
    gr_hit_tip(p, tip);
}

static void pan_control(Mixer* v, GrUi* ui, uint32_t id, GrRectF r, float pan) {
    GrCanvas* c = ui->canvas;
    GrPanel* p = &v->panel;
    const bool hot = p->hot == id || v->drag == id;
    const GrRectF tr = { r.x, roundf(r.y + r.h * 0.5f - gr_px(ui, 2.0f)), r.w, gr_px(ui, 4.0f) };
    gr_canvas_rect(c, tr, GR_C_TRACK, tr.h * 0.5f);
    const float mid = tr.x + tr.w * 0.5f, at = tr.x + tr.w * (pan + 1.0f) * 0.5f;
    gr_canvas_rect(c, (GrRectF){ fminf(mid, at), tr.y, fmaxf(1.0f, fabsf(at - mid)), tr.h }, hot ? GR_C_ACCENT_HI : GR_C_ACCENT, tr.h * 0.5f);
    gr_canvas_rect(c, (GrRectF){ roundf(mid), r.y + gr_px(ui, 2.0f), fmaxf(1.0f, gr_px(ui, 1.0f)), r.h - gr_px(ui, 4.0f) }, GR_RGBA(0xFFFFFF, 0x30), 0.0f);
    const float kw = gr_px(ui, 8.0f);
    gr_canvas_rect(c, (GrRectF){ roundf(at - kw * 0.5f), roundf(tr.y + tr.h * 0.5f - kw * 0.5f), kw, kw }, GR_C_TEXT, kw * 0.5f);
    gr_hit_add(p, id, r, GR_CURSOR_SIZEWE);
}

static const wchar_t* state_text(const GrSoundCh* ch, const GrMixChMeters* cm, bool file, wchar_t* buf, int cap) {
    if (ch->in.state == GR_MIXIO_OPENING) return file ? L"Loading\x2026" : L"Opening\x2026";
    if (ch->in.state == GR_MIXIO_FAILED) return ch->in.why[0] ? ch->in.why : L"Failed";
    if (ch->slot < 0) return L"";
    if (file) {
        if (cm->state == GR_MIX_RUNNING) { swprintf(buf, (size_t)cap, L"%d:%02d / %d:%02d", (int)cm->clip_pos / 60, (int)cm->clip_pos % 60, (int)cm->clip_len / 60, (int)cm->clip_len % 60); return buf; }
        return cm->state == GR_MIX_ENDED ? L"Ended" : L"Ready";
    }
    if (cm->state == GR_MIX_PRIMING) return L"Waiting for sound";
    swprintf(buf, (size_t)cap, L"%g kHz \x00B7 %d ch", ch->in.rate / 1000.0, ch->in.channels);
    return buf;
}

static void draw_strip(Mixer* v, GrUi* ui, int ix, GrObjId id, GrRectF r, float fall) {
    GrCanvas* c = ui->canvas;
    GrPanel* p = &v->panel;
    GrProduction* P = gr_studio();
    const GrSource* s = gr_src_get(P, id);
    if (!s) return;
    GrSoundCh ch;
    const bool has = gr_sound_channel(id, &ch);
    GrMixChMeters cm;
    memset(&cm, 0, sizeof cm);
    cm.pre_db = cm.post_db[0] = cm.post_db[1] = -90.0f;
    if (has && ch.slot >= 0) gr_mix_ch_meters(gr_sound_mixer(), ch.slot, &cm);
    Disp* d = disp_of(v, id);
    d->pre = fmaxf(cm.pre_db, fmaxf(-90.0f, d->pre - fall));
    d->l = fmaxf(cm.post_db[0], fmaxf(-90.0f, d->l - fall));
    d->r = fmaxf(cm.post_db[1], fmaxf(-90.0f, d->r - fall));
    const bool file = s->kind == GR_SRC_FILE;
    const bool on_air = has && ch.air > 0.001f && !s->mix_mute && s->mix_fader > -89.9f;
    /* Body and tally */
    gr_canvas_rect(c, r, GR_RGB(0x1B1B21), gr_px(ui, 4.0f));
    if (on_air) gr_canvas_rect(c, (GrRectF){ r.x, r.y, r.w, gr_px(ui, 3.0f) }, s->mix_afv ? GR_C_CLOSE : GR_C_ACCENT, gr_px(ui, 1.5f));
    if (id == v->sel) gr_canvas_frame(c, r, 0u, gr_px(ui, 4.0f), fmaxf(1.0f, gr_px(ui, 1.0f)), GR_C_ACCENT);
    gr_hit_add(p, gr_id(K_STRIP, (uint32_t)ix), r, GR_CURSOR_ARROW);
    gr_hit_tip(p, on_air ? (s->mix_afv ? L"On air\nIt shows in the programme scene, so it is heard (audio follows video)" : L"Always in the mix\nIt doesn't follow the programme scene")
                         : (s->mix_afv ? L"Off air\nIt follows video: heard when a layer that shows it is in the programme scene" : L"Closed or muted"));
    const float pad = gr_px(ui, 6.0f), x = r.x + pad, w = r.w - pad * 2.0f;
    GrFont* fn = font(ui, 600, 10.5f), *fs = font(ui, 400, 9.0f);
    float y = r.y + gr_px(ui, 8.0f);
    if (gr_rename_is(&v->ren, GR_OBJ_SOURCE, id)) gr_rename_draw(&v->ren, ui, p, (GrRectF){ r.x + gr_px(ui, 2.0f), y - gr_px(ui, 5.0f), r.w - gr_px(ui, 4.0f), gr_px(ui, 20.0f) });
    else {
        gr_text(c, fn, x, y + gr_font_cap(fn), s->name, GR_C_TEXT, w);
        gr_hit_add(p, gr_id(K_NAME, (uint32_t)ix), (GrRectF){ x, y - gr_px(ui, 4.0f), w, gr_px(ui, 16.0f) }, GR_CURSOR_ARROW);
        wchar_t tip[160];
        swprintf(tip, 160, L"%.63ls\nClick to select it, double-click to rename it; the right button for everything else", s->name);
        gr_hit_tip(p, tip);
    }
    y += gr_px(ui, 14.0f);
    wchar_t sb[48];
    const wchar_t* st = has ? state_text(&ch, &cm, file, sb, 48) : L"Not connected";
    const bool bad = !has || ch.in.state == GR_MIXIO_FAILED || cm.underruns || cm.overruns;
    gr_text(c, fs, x, y + gr_font_cap(fs), st, bad && ch.in.state != GR_MIXIO_OPENING ? GR_C_WARN : GR_C_TEXT_FAINT, w);
    if (cm.underruns || cm.overruns) {
        static wchar_t tip[128];
        swprintf(tip, 128, L"Its sound broke up\n%u time(s) it ran dry, %u time(s) too much arrived. Its clock is %+.0f ppm off", cm.underruns, cm.overruns, cm.ppm);
        gr_hit_add(p, gr_id(K_TIP, (uint32_t)ix), (GrRectF){ x, y - gr_px(ui, 2.0f), w, gr_px(ui, 12.0f) }, GR_CURSOR_ARROW);
        gr_hit_tip(p, tip);
    }
    y += gr_px(ui, 12.0f);
    /* Pan */
    pan_control(v, ui, gr_id(K_PAN, (uint32_t)ix), (GrRectF){ x, y, w, gr_px(ui, 16.0f) }, s->mix_pan);
    gr_hit_tip(p, L"Pan\nDrag left and right. A mono source is panned at constant power (-3 dB each side in the middle); a stereo one is balanced. Double-click: centre");
    y += gr_px(ui, 22.0f);
    /* Below: the buttons in a column at the left, the meter and the fader at the right, its value under it */
    const float value_h = gr_px(ui, 15.0f), bot = r.y + r.h - pad - value_h;
    const float top = y + gr_px(ui, 7.0f), mh = fmaxf(gr_px(ui, 30.0f), bot - top);
    const float bw = gr_px(ui, 28.0f), bg = gr_px(ui, 3.0f);
    const int nb = file ? 5 : 4;
    const float bh = GR_CLAMP((bot + value_h - y - bg * (float)(nb - 1)) / (float)nb, gr_px(ui, 14.0f), gr_px(ui, 20.0f));
    float by = y;
    toggle(ui, p, gr_id(K_MUTE, (uint32_t)ix), (GrRectF){ x, by, bw, bh }, L"M", s->mix_mute, GR_C_CLOSE, L"Mute\nTake it out of the programme");
    by += bh + bg;
    toggle(ui, p, gr_id(K_SOLO, (uint32_t)ix), (GrRectF){ x, by, bw, bh }, L"S", ch.solo, GR_C_WARN, L"Solo\nListen to it alone on the monitor, before its fader. The programme goes on as it is. Ctrl+click: only this one");
    by += bh + bg;
    toggle(ui, p, gr_id(K_AFV, (uint32_t)ix), (GrRectF){ x, by, bw, bh }, L"AFV", s->mix_afv, GR_C_ACCENT, L"Audio follows video\nOn: heard as much as it shows in the programme scene, faded with transitions. Off: always in the mix");
    by += bh + bg;
    toggle(ui, p, gr_id(K_FX, (uint32_t)ix), (GrRectF){ x, by, bw, bh }, L"FX", s->fx.on && (s->fx.nr_on || s->fx.gate_on || s->fx.eq_on || s->fx.comp_on || s->fx.lim_on), GR_C_ACCENT_HI,
           L"Processing\nOpen its noise reduction, gate, EQ, compressor and limiter in Audio Processing (lit when any is on)");
    by += bh + bg;
    if (file) {
        const bool playing = cm.state == GR_MIX_RUNNING;
        const GrRectF pr = { x, by, bw, bh };
        toggle(ui, p, gr_id(K_PLAY, (uint32_t)ix), pr, L"", playing, GR_C_OK,
               s->mix_afv ? L"Play or stop by hand\nWith audio follows video it also starts by itself when it comes on air" : L"Play from the top, or stop");
        const float q = fminf(pr.w, pr.h) * 0.5f;
        if (playing) gr_canvas_rect(c, (GrRectF){ roundf(pr.x + (pr.w - q) * 0.5f), roundf(pr.y + (pr.h - q) * 0.5f), q, q }, GR_RGB(0x101014), gr_px(ui, 1.0f));
        else gr_draw_icon(ui, GR_ICON_PLAY, (GrRectF){ pr.x + (pr.w - pr.h) * 0.5f, pr.y, pr.h, pr.h }, 12.0f, GR_C_TEXT_DIM);
    }
    const float mx = x + bw + gr_px(ui, 6.0f), mb = gr_px(ui, 4.0f);
    meter(ui, (GrRectF){ mx, top, mb, mh }, d->l);
    meter(ui, (GrRectF){ mx + mb + gr_px(ui, 1.0f), top, mb, mh }, d->r);
    gr_hit_add(p, gr_id(K_TIP, 0x8000u | (uint32_t)ix), (GrRectF){ mx, top, mb * 2.0f + 1.0f, mh }, GR_CURSOR_ARROW);
    gr_hit_tip(p, L"Level into the programme\nLeft and right after the fader, dBFS (-60 to 0). Amber from -18, red from -3");
    const float fw = gr_px(ui, 18.0f), fx = x + w - fw;
    if (mh >= gr_px(ui, 110.0f)) scale_marks(ui, (GrRectF){ fx, top, fw, mh }, fx - gr_px(ui, 2.0f));
    fader(v, ui, gr_id(K_FADER, (uint32_t)ix), (GrRectF){ fx, top, fw, mh }, s->mix_fader, ix);
    gr_hit_tip(p, L"Fader\nDrag up and down (Shift: finer), wheel: 1 dB steps. Double-click: 0 dB. At the foot it is closed");
    wchar_t t[16];
    fmt_db(s->mix_fader, t, 16);
    GrFont* fv = font(ui, 600, 10.0f);
    const float vx = mx, vw = x + w - mx;
    gr_text(c, fv, roundf(vx + (vw - gr_font_width(fv, t, -1)) * 0.5f), roundf(bot + gr_px(ui, 12.0f)), t, GR_C_TEXT_DIM, vw);
}

/* The output pickers: a button showing the device, a list of the outputs there are */
static void picker(Mixer* v, GrUi* ui, uint32_t id, GrRectF r, const wchar_t* key, const wchar_t* none, int state, const wchar_t* why, const wchar_t* tip) {
    GrResInfo list_[32];
    const int n = gr_res_list(GR_RES_AUDIO_OUT, list_, 32, false);
    const wchar_t* label = none;
    for (int i = 0; i < GR_MIN(n, 32) && key[0]; ++i) if (!wcscmp(list_[i].key, key)) label = list_[i].name;
    if (key[0] && label == none) label = L"(not connected)";
    gr_button(ui, &v->panel, id, r, label, GR_ICON_COUNT, false, true);
    static wchar_t t[2][300];
    const int k = gr_id_kind(id) == K_OUTPICK ? 0 : 1;
    swprintf(t[k], 300, L"%ls%ls%ls", tip, state == GR_MIXIO_FAILED && why[0] ? L"\nNow: " : L"", state == GR_MIXIO_FAILED ? why : L"");
    gr_hit_tip(&v->panel, t[k]);
}

/* A level slider, filled from the left */
static void level_slider(Mixer* v, GrUi* ui, uint32_t id, GrRectF r, float n) {
    GrCanvas* c = ui->canvas;
    GrPanel* p = &v->panel;
    const bool hot = p->hot == id || v->drag == id;
    n = GR_CLAMP(n, 0.0f, 1.0f);
    const GrRectF tr = { r.x, roundf(r.y + r.h * 0.5f - gr_px(ui, 2.0f)), r.w, gr_px(ui, 4.0f) };
    gr_canvas_rect(c, tr, GR_C_TRACK, tr.h * 0.5f);
    gr_canvas_rect(c, (GrRectF){ tr.x, tr.y, fmaxf(1.0f, tr.w * n), tr.h }, hot ? GR_C_ACCENT_HI : GR_C_ACCENT, tr.h * 0.5f);
    const float kw = gr_px(ui, 10.0f);
    gr_canvas_rect(c, (GrRectF){ roundf(tr.x + tr.w * n - kw * 0.5f), roundf(tr.y + tr.h * 0.5f - kw * 0.5f), kw, kw }, GR_C_TEXT, kw * 0.5f);
    gr_hit_add(p, id, r, GR_CURSOR_SIZEWE);
}

/* Where it is heard: the programme out, the monitor out, the monitor's level */
static void draw_devices(Mixer* v, GrUi* ui, GrRectF r, const GrMixIoStatus* st, const GrMixMaster* ms, const GrMixMeters* mm) {
    GrCanvas* c = ui->canvas;
    GrPanel* p = &v->panel;
    const float ch = gr_px(ui, GR_CONTROL_H);
    GrFont* fh = font(ui, 600, 10.5f), *f = font(ui, 400, 9.5f);
    const float x = r.x, w = r.w;
    float y = r.y + gr_px(ui, 2.0f);
    wchar_t t[96];
    gr_text(c, fh, x, y + gr_font_cap(fh), L"Programme out", GR_C_TEXT_DIM, w);
    y += gr_px(ui, 15.0f);
    picker(v, ui, gr_id(K_OUTPICK, 0), (GrRectF){ x, y, w, ch }, gr_sound_output(), L"None (not heard)", st->out_state, st->out_why,
           L"Programme out\nWhere the programme is heard; its clock drives the mixer. None: nothing is heard and the mixer keeps time on its own");
    y += ch + gr_px(ui, 3.0f);
    if (st->out_state == GR_MIXIO_RUNNING) swprintf(t, 96, L"%.0f ms \x00B7 %u dropout(s)", st->out_ms, st->out_glitches);
    else if (st->out_state == GR_MIXIO_FAILED) swprintf(t, 96, L"%ls", st->out_why);
    else if (st->out_state == GR_MIXIO_OPENING) swprintf(t, 96, L"Opening\x2026");
    else swprintf(t, 96, L"Not heard: on its own clock");
    gr_text(c, f, x, y + gr_font_cap(f), t, st->out_state == GR_MIXIO_FAILED ? GR_C_WARN : GR_C_TEXT_FAINT, w);
    gr_hit_add(p, gr_id(K_TIP, 0xF001), (GrRectF){ x, y - gr_px(ui, 2.0f), w, gr_px(ui, 12.0f) }, GR_CURSOR_ARROW);
    gr_hit_tip(p, L"The output's state\nWhat its buffer holds (the output's latency) and the times it ran dry");
    y += gr_px(ui, 18.0f);
    gr_text(c, fh, x, y + gr_font_cap(fh), L"Monitor out", GR_C_TEXT_DIM, w);
    y += gr_px(ui, 15.0f);
    picker(v, ui, gr_id(K_MONPICK, 0), (GrRectF){ x, y, w, ch }, gr_sound_monitor(), L"No monitor", st->mon_state, st->mon_why,
           L"Monitor out\nHeadphones or speakers for the operator: the programme, or what is soloed. On its own clock, any device");
    y += ch + gr_px(ui, 4.0f);
    const float dw = gr_px(ui, 38.0f), lw = w - dw - gr_px(ui, 6.0f), lh = gr_px(ui, 18.0f);
    level_slider(v, ui, gr_id(K_MONLVL, MASTER_IX), (GrRectF){ x, y, lw, lh }, (ms->mon_db + 60.0f) / 60.0f);
    gr_hit_tip(p, L"Monitor level\nDrag (-60 to 0 dB), wheel. Double-click: 0 dB");
    toggle(ui, p, gr_id(K_DIM, MASTER_IX), (GrRectF){ x + lw + gr_px(ui, 6.0f), y, dw, lh }, L"DIM", ms->mon_dim, GR_C_WARN, L"Dim\nThe monitor 20 dB down, for talking");
    y += lh + gr_px(ui, 4.0f);
    if (st->mon_state == GR_MIXIO_FAILED) swprintf(t, 96, L"%ls", st->mon_why);
    else swprintf(t, 96, L"Hears %ls \x00B7 %.0f dB%ls", mm->pfl ? L"the solo" : L"the programme", ms->mon_db, ms->mon_dim ? L", dimmed" : L"");
    gr_text(c, f, x, y + gr_font_cap(f), t, st->mon_state == GR_MIXIO_FAILED ? GR_C_WARN : mm->pfl ? GR_C_WARN : GR_C_TEXT_FAINT, w);
}

/* The programme: its meters and the limiter's reduction, its fader, its loudness */
static void draw_programme(Mixer* v, GrUi* ui, GrRectF r, const GrMixMaster* ms, const GrMixMeters* mm) {
    GrCanvas* c = ui->canvas;
    GrPanel* p = &v->panel;
    GrFont* fh = font(ui, 600, 10.5f), *f = font(ui, 400, 9.5f), *fb = font(ui, 600, 10.5f);
    wchar_t t[96];
    gr_text(c, fh, r.x, r.y + gr_px(ui, 2.0f) + gr_font_cap(fh), L"Programme", GR_C_TEXT_DIM, r.w);
    const float top = r.y + gr_px(ui, 24.0f), foot = gr_px(ui, 30.0f), mh = fmaxf(gr_px(ui, 30.0f), r.y + r.h - top - foot);
    const float bw = gr_px(ui, 9.0f);
    float x = r.x;
    meter(ui, (GrRectF){ x, top, bw, mh }, v->prog_l);
    meter(ui, (GrRectF){ x + bw + gr_px(ui, 2.0f), top, bw, mh }, v->prog_r);
    gr_hit_add(p, gr_id(K_TIP, 0xF002), (GrRectF){ x, top, bw * 2.0f + 2.0f, mh }, GR_CURSOR_ARROW);
    gr_hit_tip(p, L"Programme\nLeft and right after the safety limiter, dBFS (-60 to 0)");
    const GrRectF lr = { x + bw * 2.0f + gr_px(ui, 6.0f), top, gr_px(ui, 5.0f), mh };
    gr_canvas_rect(c, lr, GR_C_TRACK, 0.0f);
    gr_canvas_rect(c, (GrRectF){ lr.x, lr.y, lr.w, lr.h * GR_CLAMP(mm->lim_db / 12.0f, 0.0f, 1.0f) }, GR_C_WARN, 0.0f);
    gr_hit_add(p, gr_id(K_TIP, 0xF003), (GrRectF){ lr.x - 2.0f, lr.y, lr.w + 4.0f, lr.h }, GR_CURSOR_ARROW);
    static wchar_t limtip[96];
    swprintf(limtip, 96, L"Safety limiter\nWhat it takes away now: %.1f dB (0 to 12, down from the top)", mm->lim_db);
    gr_hit_tip(p, limtip);
    const float fw = gr_px(ui, 20.0f), fx = lr.x + lr.w + gr_px(ui, 22.0f);
    if (mh >= gr_px(ui, 90.0f)) scale_marks(ui, (GrRectF){ fx, top, fw, mh }, fx - gr_px(ui, 3.0f));
    fader(v, ui, gr_id(K_FADER, MASTER_IX), (GrRectF){ fx, top, fw, mh }, ms->gain_db, GR_MIX_MAX);
    gr_hit_tip(p, L"Programme fader\nThe whole mix, before the safety limiter. Double-click: 0 dB");
    fmt_db(ms->gain_db, t, 16);
    gr_text(c, fb, roundf(fx + fw * 0.5f - gr_font_width(fb, t, -1) * 0.5f), roundf(top + mh + gr_px(ui, 14.0f)), t, GR_C_TEXT_DIM, 0.0f);
    /* At the right: loudness and the ceiling, one under the other */
    const float lx = fx + fw + gr_px(ui, 12.0f), lw = r.x + r.w - lx;
    struct { const wchar_t* k; float val; const wchar_t* tip; } rows[4] = {
        { L"M", mm->loud.momentary, L"Momentary loudness\nThe programme's last 400 ms, EBU R128, LUFS" },
        { L"S", mm->loud.short_term, L"Short-term loudness\nThe last 3 s, LUFS. Broadcast targets: -23 (EBU R128), -24 (ATSC A/85)" },
        { L"I", mm->loud.integrated, L"Integrated loudness\nSince the meters were reset, LUFS. Click to reset" },
        { L"TP", mm->loud.tp_max_db, L"True peak\nThe highest since the reset, dBTP" } };
    float ly = top;
    const float row = GR_CLAMP(mh / 6.0f, gr_px(ui, 16.0f), gr_px(ui, 22.0f));
    if (lw >= gr_px(ui, 50.0f)) {
        for (int i = 0; i < 4; ++i) {
            gr_text(c, f, lx, ly + gr_font_cap(fb), rows[i].k, GR_C_TEXT_FAINT, 0.0f);
            if (rows[i].val > -69.9f) swprintf(t, 96, L"%.1f", rows[i].val); else wcscpy(t, L"\x2014");
            gr_text(c, fb, lx + gr_px(ui, 18.0f), ly + gr_font_cap(fb), t, GR_C_TEXT, lw - gr_px(ui, 18.0f));
            gr_hit_add(p, i == 2 ? gr_id(K_RESET, MASTER_IX) : gr_id(K_TIP, 0xF010u + (uint32_t)i), (GrRectF){ lx, ly - gr_px(ui, 3.0f), lw, row }, i == 2 ? GR_CURSOR_HAND : GR_CURSOR_ARROW);
            gr_hit_tip(p, rows[i].tip);
            ly += row;
        }
        ly += gr_px(ui, 4.0f);
        swprintf(t, 96, L"Ceiling %.1f", ms->ceiling_dbtp);
        const GrRectF cr = { lx, ly, lw, row };
        gr_text(c, f, cr.x, cr.y + gr_font_cap(f), t, p->hot == gr_id(K_CEIL, MASTER_IX) || v->drag == gr_id(K_CEIL, MASTER_IX) ? GR_C_TEXT : GR_C_TEXT_DIM, cr.w);
        gr_hit_add(p, gr_id(K_CEIL, MASTER_IX), (GrRectF){ cr.x, cr.y - gr_px(ui, 3.0f), cr.w, cr.h }, GR_CURSOR_SIZENS);
        gr_hit_tip(p, L"Safety limiter's ceiling, dBTP\nNo true peak above it reaches the output. Wheel, or drag up and down; -1 for EBU R128 delivery. Double-click: -1");
    }
    /* At the foot: what the mixer costs */
    static wchar_t loadtip[128];
    swprintf(t, 96, L"Mixer %.1f%% \x00B7 %d ms", mm->load * 100.0, (int)lrint(mm->latency * 1000.0 / 48000.0));
    const float fy = r.y + r.h - gr_px(ui, 2.0f);
    gr_text(c, f, lx, fy, t, GR_C_TEXT_FAINT, lw);
    gr_hit_add(p, gr_id(K_TIP, 0xF020), (GrRectF){ lx, fy - gr_px(ui, 12.0f), lw, gr_px(ui, 14.0f) }, GR_CURSOR_ARROW);
    swprintf(loadtip, 128, L"The mixer\nEach block takes %.1f%% of its time, shared among %d threads; %d ms from input to output", mm->load * 100.0, mm->hands, (int)lrint(mm->latency * 1000.0 / 48000.0));
    gr_hit_tip(p, loadtip);
}

/* The two sections one under the other when there is height, side by side when not */
static float master_width(GrUi* ui, float h) { return h >= gr_px(ui, 400.0f) ? gr_px(ui, 210.0f) : gr_px(ui, 400.0f); }

static void draw_master(Mixer* v, GrUi* ui, GrRectF m, float fall) {
    GrCanvas* c = ui->canvas;
    GrMixer* mx = gr_sound_mixer();
    gr_canvas_rect(c, m, GR_C_CHROME, 0.0f);
    if (!mx) return;
    GrMixMeters mm;
    gr_mix_meters(mx, &mm);
    GrMixIoStatus st;
    gr_mixio_status(gr_sound_io(), &st);
    GrMixMaster ms;
    gr_sound_master(&ms);
    v->prog_l = fmaxf(mm.prog_db[0], fmaxf(-90.0f, v->prog_l - fall));
    v->prog_r = fmaxf(mm.prog_db[1], fmaxf(-90.0f, v->prog_r - fall));
    const float pad = gr_px(ui, 10.0f), dev_h = gr_px(ui, 162.0f);
    const GrRectF in = { m.x + pad, m.y + pad, m.w - pad * 2.0f, m.h - pad * 2.0f };
    if (in.w < gr_px(ui, 330.0f) && in.h < dev_h + gr_px(ui, 190.0f)) {
        /* Narrow and short: the two outputs as pickers on top, the programme under them */
        const float ch = gr_px(ui, GR_CONTROL_H), g = gr_px(ui, 4.0f);
        picker(v, ui, gr_id(K_OUTPICK, 0), (GrRectF){ in.x, in.y, in.w, ch }, gr_sound_output(), L"Out: none", st.out_state, st.out_why,
               L"Programme out\nWhere the programme is heard; its clock drives the mixer. None: nothing is heard and the mixer keeps time on its own");
        picker(v, ui, gr_id(K_MONPICK, 0), (GrRectF){ in.x, in.y + ch + g, in.w, ch }, gr_sound_monitor(), L"No monitor", st.mon_state, st.mon_why,
               L"Monitor out\nHeadphones or speakers for the operator: the programme, or what is soloed. Its level and DIM show when the mixer is wider");
        const float py = in.y + (ch + g) * 2.0f + gr_px(ui, 2.0f);
        draw_programme(v, ui, (GrRectF){ in.x, py, in.w, in.y + in.h - py }, &ms, &mm);
    } else if (in.h >= dev_h + gr_px(ui, 190.0f) || in.w < gr_px(ui, 330.0f)) {
        draw_devices(v, ui, (GrRectF){ in.x, in.y, in.w, dev_h }, &st, &ms, &mm);
        gr_canvas_rect(c, (GrRectF){ in.x, in.y + dev_h + gr_px(ui, 2.0f), in.w, fmaxf(1.0f, gr_px(ui, 1.0f)) }, GR_C_LINE, 0.0f);
        draw_programme(v, ui, (GrRectF){ in.x, in.y + dev_h + gr_px(ui, 12.0f), in.w, in.h - dev_h - gr_px(ui, 12.0f) }, &ms, &mm);
    } else {
        const float dw = fminf(gr_px(ui, 190.0f), in.w * 0.5f);
        draw_devices(v, ui, (GrRectF){ in.x, in.y, dw - pad, in.h }, &st, &ms, &mm);
        gr_canvas_rect(c, (GrRectF){ in.x + dw, in.y, fmaxf(1.0f, gr_px(ui, 1.0f)), in.h }, GR_C_LINE, 0.0f);
        draw_programme(v, ui, (GrRectF){ in.x + dw + pad, in.y, in.w - dw - pad, in.h }, &ms, &mm);
    }
}

static void draw(GrPanel* p, GrUi* ui, GrRectF body) {
    Mixer* v = of(p);
    GrCanvas* c = ui->canvas;
    gr_canvas_rect(c, body, GR_C_PANEL, 0.0f);
    list(v);
    const GrSelection sl = gr_selection();
    v->sel = sl.kind == GR_SEL_OBJECT && sl.obj_type == GR_OBJ_SOURCE ? sl.obj : 0;
    const double now = (double)GetTickCount64();
    const float fall = v->disp_ms > 0.0 ? (float)((now - v->disp_ms) * 0.02) : 0.0f;
    v->disp_ms = now;
    /* The master at the right, or along the bottom when narrow */
    const float mw = master_width(ui, body.h);
    const bool wide = body.w >= mw + gr_px(ui, 260.0f);
    GrRectF master, area;
    if (wide) { master = (GrRectF){ body.x + body.w - mw, body.y, mw, body.h }; area = (GrRectF){ body.x, body.y, body.w - mw, body.h }; }
    else if (body.h < gr_px(ui, 420.0f)) {
        /* Short and narrow: a slim master at the right, so the strips keep their height */
        const float cw = GR_CLAMP(body.w - gr_px(ui, 100.0f), gr_px(ui, 150.0f), gr_px(ui, 190.0f));
        master = (GrRectF){ body.x + body.w - cw, body.y, cw, body.h };
        area = (GrRectF){ body.x, body.y, body.w - cw, body.h };
    } else {
        const float mh = fminf(gr_px(ui, 380.0f), body.h * 0.6f);
        master = (GrRectF){ body.x, body.y + body.h - mh, body.w, mh };
        area = (GrRectF){ body.x, body.y, body.w, body.h - mh };
    }
    v->strips = area;
    const float pad = gr_px(ui, 8.0f), sw = gr_px(ui, 92.0f), gap = gr_px(ui, 4.0f);
    bool moving = false;
    if (!v->n) {
        GrFont* fb = font(ui, 600, 13.0f), *f = font(ui, 400, 11.0f);
        const float cy = area.y + area.h * 0.5f - gr_px(ui, 10.0f), room = area.w - gr_px(ui, 20.0f);
        const wchar_t* a = L"No sound sources", *b1 = L"Add a microphone, an input or a sound file", *b2 = L"to the production (I/O, Media, Scene Composer)";
        gr_text(c, fb, roundf(area.x + fmaxf(gr_px(ui, 10.0f), (area.w - gr_font_width(fb, a, -1)) * 0.5f)), cy - gr_px(ui, 4.0f), a, GR_C_TEXT_DIM, room);
        gr_text(c, f, roundf(area.x + fmaxf(gr_px(ui, 10.0f), (area.w - gr_font_width(f, b1, -1)) * 0.5f)), cy + gr_px(ui, 16.0f), b1, GR_C_TEXT_FAINT, room);
        gr_text(c, f, roundf(area.x + fmaxf(gr_px(ui, 10.0f), (area.w - gr_font_width(f, b2, -1)) * 0.5f)), cy + gr_px(ui, 32.0f), b2, GR_C_TEXT_FAINT, room);
    } else {
        /* Strips across, scrolled sideways when they don't fit */
        const float sb_h = gr_px(ui, 8.0f);
        v->hs.view = area.w - pad * 2.0f;
        v->hs.content = (sw + gap) * (float)v->n - gap;
        gr_scroll_clamp(&v->hs);
        const bool scroll = v->hs.content > v->hs.view;
        const float sh = area.h - pad * 2.0f - (scroll ? sb_h + gr_px(ui, 4.0f) : 0.0f);
        const GrRectI was = gr_canvas_clip_push(c, (GrRectI){ (int)(area.x + pad), (int)area.y, (int)(area.x + area.w - pad), (int)(area.y + area.h) });
        for (int i = 0; i < v->n; ++i) {
            const float sx = area.x + pad + (sw + gap) * (float)i - v->hs.pos;
            if (sx + sw < area.x || sx > area.x + area.w) continue;
            draw_strip(v, ui, i, v->ids[i], (GrRectF){ roundf(sx), area.y + pad, sw, sh }, fall);
        }
        gr_canvas_clip(c, was);
        if (scroll) {
            const GrRectF tr = { area.x + pad, area.y + area.h - pad - sb_h, area.w - pad * 2.0f, sb_h };
            gr_canvas_rect(c, tr, GR_C_TRACK, sb_h * 0.5f);
            const float tw = fmaxf(gr_px(ui, 24.0f), tr.w * v->hs.view / v->hs.content);
            const float tx = tr.x + (tr.w - tw) * (v->hs.pos / (v->hs.content - v->hs.view));
            gr_canvas_rect(c, (GrRectF){ tx, tr.y, tw, tr.h }, p->hot == gr_id(K_HSCROLL, 0) || v->drag == gr_id(K_HSCROLL, 0) ? GR_C_TEXT_DIM : GR_C_TEXT_FAINT, sb_h * 0.5f);
            gr_hit_add(p, gr_id(K_HSCROLL, 0), tr, GR_CURSOR_HAND);
            gr_hit_tip(p, L"More strips\nDrag, or turn the wheel over the strips");
        }
    }
    draw_master(v, ui, master, fall);
    if (gr_studio()->error[0] && v->sel) {
        GrFont* fe = font(ui, 400, 10.5f);
        const float eh = gr_px(ui, 22.0f);
        gr_canvas_rect(c, (GrRectF){ area.x, area.y, area.w, eh }, GR_C_CHROME, 0.0f);
        gr_text(c, fe, area.x + pad, roundf(area.y + (eh + gr_font_cap(fe)) * 0.5f), gr_studio()->error, GR_C_WARN, area.w - pad * 2.0f);
    }
    gr_popup_draw(&v->pop, ui, p, body);
    /* Redrawn while anything moves: a bar up, falling, a clip playing */
    for (int i = 0; i < GR_MIX_MAX && !moving; ++i) if (v->disp[i].src && (v->disp[i].l > -89.9f || v->disp[i].r > -89.9f)) moving = true;
    if (v->prog_l > -89.9f || v->prog_r > -89.9f) moving = true;
    if (p->shown && moving) gr_panel_damage_all(p);
}
/* ---- Input --------------------------------------------------------------------------------------------- */

static GrObjId strip_id(Mixer* v, uint32_t i) { return i < (uint32_t)v->n ? v->ids[i] : 0; }

static void show_fx(GrObjId id) {
    GrProduction* P = gr_studio();
    const GrSource* s = gr_src_get(P, id);
    if (!s) return;
    GrPreviewSource ps;
    memset(&ps, 0, sizeof ps);
    if (s->kind == GR_SRC_FILE) {
        ps.kind = GR_PREVIEW_SOUND;
        wcsncpy(ps.path, s->path, MAX_PATH - 1);
        wcsncpy(ps.name, s->name, 127);
    } else {
        GrResInfo r;
        if (!s->res || !gr_res_get(s->res, &r)) return;
        ps.kind = GR_PREVIEW_AUDIO;
        ps.res = r.id;
        wcsncpy(ps.path, r.key, MAX_PATH - 1);
        ps.ext = (uint64_t)r.kind | (r.kind == GR_RES_APP_LOOPBACK ? r.ext << 32 : 0);
        wcsncpy(ps.name, r.name, 127);
        wcsncpy(ps.detail, r.detail, 127);
    }
    gr_preview_show(&ps);
    const int cmd = gr_cmd_find("window.audioproc");
    if (cmd && !gr_cmd_checked(cmd)) gr_cmd_run(cmd, 0);
}

static void open_picker(Mixer* v, int what, uint32_t id) {
    v->nouts = GR_MIN(gr_res_list(GR_RES_AUDIO_OUT, v->outs, 32, false), 32);
    v->pop_what = what;
    gr_popup_open(&v->pop, K_POP, gr_hit_rect(&v->panel, id), 0);
    const wchar_t* cur = what == POP_OUT ? gr_sound_output() : gr_sound_monitor();
    GrPopItem* it = gr_popup_add(&v->pop, what == POP_OUT ? L"None (not heard)" : L"No monitor", 0, true);
    if (it) { it->checked = !cur[0]; wcscpy(it->tip, what == POP_OUT ? L"Nothing is heard; the mixer keeps time on its own clock" : L"The operator listens elsewhere"); }
    for (int i = 0; i < v->nouts; ++i) {
        it = gr_popup_add(&v->pop, v->outs[i].name, i + 1, true);
        if (!it) break;
        it->checked = !wcscmp(cur, v->outs[i].key);
        if (v->outs[i].is_default) wcscpy(it->detail, L"default");
    }
}

/* ---- A strip's menu ------------------------------------------------------------------------------------- */

/* Does anything on air show it? Then it can't go. */
static bool in_use(GrObjId id) {
    GrProduction* P = gr_studio();
    for (size_t k = 0; k < P->scenes.count; ++k) {
        const GrScene* sc = &P->scenes.items[k];
        if (!gr_scene_on_air(P, sc->id)) continue;
        for (size_t i = 0; i < sc->layers.count; ++i) if (sc->layers.items[i].kind == GR_LK_SOURCE && sc->layers.items[i].source == id) return true;
    }
    return false;
}

static int used_in(GrObjId id) {
    GrProduction* P = gr_studio();
    int n = 0;
    for (size_t k = 0; k < P->scenes.count; ++k)
        for (size_t i = 0; i < P->scenes.items[k].layers.count; ++i) n += P->scenes.items[k].layers.items[i].kind == GR_LK_SOURCE && P->scenes.items[k].layers.items[i].source == id;
    return n;
}

static void remove_strip(GrObjId id) {
    GrProduction* P = gr_studio();
    const GrSource* s = gr_src_get(P, id);
    if (!s) return;
    if (in_use(id)) { swprintf(P->error, 160, L"\x201C%.60ls\x201D is on air: take it off air first", s->name); return; }
    gr_select_clear();
    gr_src_remove(P, id);
}

static void open_strip(Mixer* v, GrRectF at, GrObjId id) {
    const GrSource* s = gr_src_get(gr_studio(), id);
    if (!s) return;
    GrSoundCh ch;
    const bool has = gr_sound_channel(id, &ch), air = in_use(id);
    const int uses = used_in(id);
    v->pop_what = POP_STRIP;
    v->sel = id;
    gr_popup_open(&v->pop, K_POP, at, 0);
    GrPopItem* it = gr_popup_add(&v->pop, L"Rename", CMD_RENAME, true);
    if (it) { it->icon = GR_ICON_PENCIL; wcscpy(it->detail, L"F2"); }
    it = gr_popup_add(&v->pop, L"Processing\x2026", CMD_FX, true);
    if (it) it->icon = GR_ICON_SLIDERS;
    it = gr_popup_add(&v->pop, L"Mute", CMD_MUTE, true);
    if (it) it->checked = s->mix_mute;
    it = gr_popup_add(&v->pop, L"Solo", CMD_SOLO, has);
    if (it) it->checked = has && ch.solo;
    it = gr_popup_add(&v->pop, L"Audio follows video", CMD_AFV, true);
    if (it) it->checked = s->mix_afv;
    gr_popup_add(&v->pop, L"Fader to 0 dB", CMD_ZERO, s->mix_fader != 0.0f);
    gr_popup_add(&v->pop, L"Pan to the centre", CMD_CENTRE, s->mix_pan != 0.0f);
    it = gr_popup_add(&v->pop, L"Remove", CMD_REMOVE, !air);
    if (it) {
        it->icon = GR_ICON_TRASH;
        wcscpy(it->detail, air ? L"on air" : L"Del");
        if (air) wcscpy(it->tip, L"It is on air: take it off air first");
        else if (uses) swprintf(it->tip, 200, L"Takes this source out of the production, with the %d layer%ls that show it. Ctrl+Z brings it back", uses, uses == 1 ? L"" : L"s");
        else wcscpy(it->tip, L"Takes this source out of the production: no layer shows it. Ctrl+Z brings it back");
    }
}

static void strip_cmd(Mixer* v, int cmd) {
    const GrObjId id = v->sel;
    GrSoundCh ch;
    const GrSource* s = gr_src_get(gr_studio(), id);
    if (!s) return;
    switch (cmd) {
        case CMD_RENAME: gr_rename_start(&v->ren, &v->panel, gr_id(K_NAME, MASTER_IX), GR_OBJ_SOURCE, id, 0); break;
        case CMD_MUTE: set_prop(id, "mix.mute", s->mix_mute ? L"false" : L"true"); break;
        case CMD_SOLO: if (gr_sound_channel(id, &ch)) gr_sound_solo(id, !ch.solo); break;
        case CMD_AFV: set_prop(id, "mix.afv", s->mix_afv ? L"false" : L"true"); break;
        case CMD_ZERO: set_num(id, "mix.fader", 0.0f); break;
        case CMD_CENTRE: set_num(id, "mix.pan", 0.0f); break;
        case CMD_FX: show_fx(id); break;
        case CMD_REMOVE: remove_strip(id); break;
        default: break;
    }
}

static void context(GrPanel* p, uint32_t id, float x, float y) {
    Mixer* v = of(p);
    gr_popup_close(&v->pop);
    gr_rename_end(&v->ren, p, true);
    const uint32_t kind = gr_id_kind(id), i = gr_id_index(id);
    const bool strip = (kind == K_TIP && (i & 0xF000) != 0xF000) || kind == K_STRIP || kind == K_NAME || (i != MASTER_IX && (kind == K_FADER || kind == K_PAN || kind == K_MUTE || kind == K_SOLO || kind == K_AFV || kind == K_FX || kind == K_PLAY));
    const GrObjId sid = strip ? strip_id(v, i & 0xFFF) : 0;
    if (sid) { gr_select_object(GR_OBJ_SOURCE, sid, 0); open_strip(v, (GrRectF){ x, y, 1.0f, 1.0f }, sid); }
    gr_panel_damage_all(p);
}

static void press(GrPanel* p, uint32_t id, float x, float y, int clicks, bool shift, bool ctrl) {
    Mixer* v = of(p);
    bool mine;
    const int cmd = gr_popup_press(&v->pop, id, &mine);
    if (mine) {
        if (cmd >= 0 && v->pop_what == POP_STRIP) strip_cmd(v, cmd);
        else if (cmd >= 0) {
            const wchar_t* key = cmd == 0 ? L"" : (cmd - 1 < v->nouts ? v->outs[cmd - 1].key : NULL);
            if (key) { if (v->pop_what == POP_OUT) gr_sound_set_output(key); else gr_sound_set_monitor(key); }
        }
        gr_panel_damage_all(p);
        return;
    }
    if (gr_rename_press(&v->ren, p, id, x, clicks, shift)) return;
    const uint32_t kind = gr_id_kind(id), i = gr_id_index(id);
    const GrObjId sid = strip_id(v, i);
    GrProduction* P = gr_studio();
    const GrSource* s = sid ? gr_src_get(P, sid) : NULL;
    GrMixMaster ms;
    gr_sound_master(&ms);
    v->drag = 0;
    switch (kind) {
        case K_FADER:
            if (i == MASTER_IX) {
                if (clicks == 2) { ms.gain_db = 0.0f; gr_sound_set_master(&ms); break; }
                v->drag_v = ms.gain_db;
            } else if (s) {
                if (clicks == 2) { set_num(sid, "mix.fader", 0.0f); break; }
                v->drag_v = s->mix_fader;
            } else break;
            v->drag = id; v->drag_y = y;
            break;
        case K_PAN:
            if (!s) break;
            if (clicks == 2) { set_num(sid, "mix.pan", 0.0f); break; }
            v->drag = id; v->drag_x = x; v->drag_v = s->mix_pan;
            break;
        case K_MONLVL:
            if (clicks == 2) { ms.mon_db = 0.0f; gr_sound_set_master(&ms); break; }
            v->drag = id; v->drag_x = x; v->drag_v = ms.mon_db;
            break;
        case K_CEIL:
            if (clicks == 2) { ms.ceiling_dbtp = -1.0f; gr_sound_set_master(&ms); break; }
            v->drag = id; v->drag_y = y; v->drag_v = ms.ceiling_dbtp;
            break;
        case K_STRIP: case K_NAME:
            if (!s) break;
            gr_select_object(GR_OBJ_SOURCE, sid, 0);
            if (kind == K_NAME && clicks == 2) gr_rename_start(&v->ren, p, gr_id(K_NAME, MASTER_IX), GR_OBJ_SOURCE, sid, 0);
            break;
        case K_MUTE: if (s) set_prop(sid, "mix.mute", s->mix_mute ? L"false" : L"true"); break;
        case K_AFV: if (s) set_prop(sid, "mix.afv", s->mix_afv ? L"false" : L"true"); break;
        case K_SOLO:
            if (s) {
                GrSoundCh ch;
                gr_sound_channel(sid, &ch);
                if (ctrl) for (int k = 0; k < v->n; ++k) if (v->ids[k] != sid) gr_sound_solo(v->ids[k], false);
                gr_sound_solo(sid, ctrl ? true : !ch.solo);
            }
            break;
        case K_FX: if (s) show_fx(sid); break;
        case K_PLAY:
            if (s) {
                GrSoundCh ch;
                GrMixChMeters cm;
                memset(&cm, 0, sizeof cm);
                if (gr_sound_channel(sid, &ch) && ch.slot >= 0) gr_mix_ch_meters(gr_sound_mixer(), ch.slot, &cm);
                gr_sound_clip(sid, cm.state != GR_MIX_RUNNING);
            }
            break;
        case K_OUTPICK: open_picker(v, POP_OUT, id); break;
        case K_MONPICK: open_picker(v, POP_MON, id); break;
        case K_DIM: ms.mon_dim = !ms.mon_dim; gr_sound_set_master(&ms); break;
        case K_RESET: gr_mix_reset_loudness(gr_sound_mixer()); break;
        case K_HSCROLL: v->drag = id; v->drag_x = x; v->drag_v = v->hs.pos; break;
        default: break;
    }
    gr_panel_damage_all(p);
}

static void drag(GrPanel* p, uint32_t id, float x, float y) {
    Mixer* v = of(p);
    if (gr_rename_drag(&v->ren, p, id, x)) return;
    if (!v->drag) return;
    const uint32_t kind = gr_id_kind(v->drag), i = gr_id_index(v->drag);
    const float k = GetKeyState(VK_SHIFT) < 0 ? 0.1f : 1.0f;
    GrMixMaster ms;
    gr_sound_master(&ms);
    if (kind == K_FADER) {
        const GrRectF tr = v->fader_r[i == MASTER_IX ? GR_MIX_MAX : GR_MIN(i, GR_MIX_MAX)];
        if (tr.h <= 0.0f) return;
        const float pos = db_to_pos(v->drag_v) - (y - v->drag_y) / tr.h * k;
        const float db = roundf(pos_to_db(GR_CLAMP(pos, 0.0f, 1.0f)) * 10.0f) / 10.0f;
        if (i == MASTER_IX) { ms.gain_db = db; gr_sound_set_master(&ms); }
        else { const GrObjId sid = strip_id(v, i); if (sid) set_num(sid, "mix.fader", db); }
    } else if (kind == K_PAN) {
        const GrObjId sid = strip_id(v, i);
        const GrRectF r = gr_hit_rect(p, v->drag);
        if (sid && r.w > 0.0f) set_num(sid, "mix.pan", roundf(GR_CLAMP(v->drag_v + (x - v->drag_x) / r.w * 2.0f * k, -1.0f, 1.0f) * 100.0f) / 100.0f);
    } else if (kind == K_MONLVL) {
        const GrRectF r = gr_hit_rect(p, v->drag);
        if (r.w > 0.0f) { ms.mon_db = roundf(GR_CLAMP(v->drag_v + (x - v->drag_x) / r.w * 60.0f * k, -60.0f, 0.0f)); gr_sound_set_master(&ms); }
    } else if (kind == K_CEIL) {
        ms.ceiling_dbtp = roundf(GR_CLAMP(v->drag_v - (y - v->drag_y) * 0.05f * k, -20.0f, 0.0f) * 10.0f) / 10.0f;
        gr_sound_set_master(&ms);
    } else if (kind == K_HSCROLL) {
        const float tw = v->strips.w;
        if (tw > 0.0f && v->hs.view > 0.0f) { v->hs.pos = v->drag_v + (x - v->drag_x) * v->hs.content / tw; gr_scroll_clamp(&v->hs); }
    }
    gr_panel_damage_all(p);
}

static void release(GrPanel* p, uint32_t id, float x, float y, bool inside) {
    (void)id; (void)x; (void)y; (void)inside;
    of(p)->drag = 0;
    gr_panel_damage_all(p);
}

static bool wheel(GrPanel* p, float x, float y, float dy) {
    Mixer* v = of(p);
    if (gr_popup_wheel(&v->pop, x, y, dy)) { gr_panel_damage_all(p); return true; }
    const uint32_t hot = p->hot, kind = gr_id_kind(hot), i = gr_id_index(hot);
    const float step = (dy < 0 ? 1.0f : -1.0f) * (GetKeyState(VK_SHIFT) < 0 ? 0.1f : 1.0f);
    GrMixMaster ms;
    gr_sound_master(&ms);
    const GrObjId sid = strip_id(v, i);
    const GrSource* s = sid ? gr_src_get(gr_studio(), sid) : NULL;
    if (kind == K_FADER && i == MASTER_IX) { ms.gain_db = GR_CLAMP(ms.gain_db + step, -90.0f, 12.0f); gr_sound_set_master(&ms); }
    else if (kind == K_FADER && s) set_num(sid, "mix.fader", GR_CLAMP(s->mix_fader <= -89.9f && step > 0 ? -60.0f : s->mix_fader + step, -90.0f, 12.0f));
    else if (kind == K_PAN && s) set_num(sid, "mix.pan", GR_CLAMP(s->mix_pan + step * 0.05f, -1.0f, 1.0f));
    else if (kind == K_MONLVL) { ms.mon_db = GR_CLAMP(ms.mon_db + step, -60.0f, 0.0f); gr_sound_set_master(&ms); }
    else if (kind == K_CEIL) { ms.ceiling_dbtp = GR_CLAMP(ms.ceiling_dbtp + step * 0.1f, -20.0f, 0.0f); gr_sound_set_master(&ms); }
    else if (gr_scroll_by(&v->hs, dy)) {}
    gr_panel_damage_all(p);
    return true;
}

static bool key(GrPanel* p, UINT vk, bool ctrl, bool shift) {
    Mixer* v = of(p);
    if (gr_popup_key(&v->pop, vk)) { gr_panel_damage_all(p); return true; }
    if (gr_rename_key(&v->ren, p, vk, ctrl, shift)) return true;
    if (ctrl) return false;
    int at = -1;
    for (int i = 0; i < v->n; ++i) if (v->ids[i] == v->sel) at = i;
    switch (vk) {
        case VK_LEFT: case VK_RIGHT: {
            if (!v->n) return false;
            const int to = at < 0 ? 0 : GR_CLAMP(at + (vk == VK_RIGHT ? 1 : -1), 0, v->n - 1);
            const float step = gr_px(&p->ui, 96.0f);
            v->hs.pos = fminf(v->hs.pos, step * (float)to);
            v->hs.pos = fmaxf(v->hs.pos, step * (float)(to + 1) - v->hs.view);
            gr_scroll_clamp(&v->hs);
            gr_select_object(GR_OBJ_SOURCE, v->ids[to], 0);
            break;
        }
        case VK_F2: if (at < 0) return false; strip_cmd(v, CMD_RENAME); break;
        case VK_DELETE: if (at < 0) return false; remove_strip(v->sel); break;
        default: return false;
    }
    gr_panel_damage_all(p);
    return true;
}

static bool chr(GrPanel* p, wchar_t c) { return gr_rename_chr(&of(p)->ren, p, c); }

static void on_change(void* ctx, const GrEvent* e) { (void)e; gr_panel_damage_all(&((Mixer*)ctx)->panel); }

GrPanel* gr_mixer_panel_create(void) {
    Mixer* v = (Mixer*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->prog_l = v->prog_r = -90.0f;
    v->sub_studio = gr_event_subscribe(gr_studio_topic(), on_change, v);
    v->sub_sel = gr_event_subscribe(gr_select_topic(), on_change, v);
    v->sub_sound = gr_sound_topic() ? gr_event_subscribe(gr_sound_topic(), on_change, v) : 0;
    GrPanel* p = &v->panel;
    p->id = "mixer";
    p->title = L"Mixer";
    p->ctx = v;
    p->draw = draw;
    p->press = press;
    p->drag = drag;
    p->release = release;
    p->wheel = wheel;
    p->key = key;
    p->chr = chr;
    p->context = context;
    return p;
}

void gr_mixer_panel_destroy(GrPanel* p) {
    if (!p) return;
    Mixer* v = of(p);
    gr_event_unsubscribe(v->sub_studio);
    gr_event_unsubscribe(v->sub_sel);
    if (v->sub_sound) gr_event_unsubscribe(v->sub_sound);
    gr_popup_free(&v->pop);
    gr_panel_free(p);
    free(v);
}
