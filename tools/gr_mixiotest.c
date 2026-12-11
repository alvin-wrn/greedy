/* The mixer's device engine with no device at all (engine/gr_mixio): its own clock keeps time, and a sound
   file goes in, plays and is heard in the programme. No audio endpoint is opened. */

#include "engine/gr_mixio.h"
#include "base/gr_clock.h"
#include "base/gr_mclock.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <objbase.h>

static int checks, failures;
#define CHECK(cond, what) do { checks++; if (!(cond)) { failures++; printf("  FAILED: %s (line %d)\n", what, __LINE__); } } while (0)

/* A 16-bit stereo WAV: a 1 kHz sine at half scale, 3 s, 44.1 kHz (not the mixer's rate) */
static bool write_wav(const wchar_t* path, int secs) {
    const int rate = 44100, n = rate * secs;
    FILE* f = _wfopen(path, L"wb");
    if (!f) return false;
    const uint32_t data = (uint32_t)n * 4, riff = 36 + data, fmt = 16, byterate = (uint32_t)rate * 4, srate = (uint32_t)rate;
    const uint16_t pcm = 1, ch = 2, align = 4, bits = 16;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmt, 4, 1, f);
    fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&srate, 4, 1, f); fwrite(&byterate, 4, 1, f); fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
    for (int i = 0; i < n; ++i) {
        const int16_t s = (int16_t)lrint(16384.0 * sin(2.0 * 3.14159265358979 * 1000.0 * i / rate));
        fwrite(&s, 2, 1, f); fwrite(&s, 2, 1, f);
    }
    fclose(f);
    return true;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    gr_clock_init();
    gr_mclock_init();
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    wchar_t path[MAX_PATH];
    GetTempPathW(MAX_PATH, path);
    wcscat(path, L"gr_mixiotest.wav");
    CHECK(write_wav(path, 3), "a test file is written");

    GrMixer* m = gr_mix_create(48000);
    GrMixIo* io = gr_mixio_create(m);
    CHECK(io != NULL, "the engine starts");
    /* Nothing chosen: on its own clock, in time */
    Sleep(200);
    GrMixMeters mm;
    gr_mix_meters(m, &mm);
    const double t0 = gr_clock_ms();
    const uint64_t f0 = mm.frames;
    Sleep(2000);
    gr_mix_meters(m, &mm);
    const double secs = (gr_clock_ms() - t0) / 1000.0, made = (double)(mm.frames - f0) / 48000.0;
    GrMixIoStatus st;
    gr_mixio_status(io, &st);
    printf("  no device: %.3f s of sound made in %.3f s (state %s)\n", made, secs, st.out_state == GR_MIXIO_OFF ? "off: own clock" : "?");
    CHECK(st.out_state == GR_MIXIO_OFF && fabs(made - secs) < 0.03, "with no device the mixer keeps time on its own clock");

    /* A file in: decoded, opened as a channel, played */
    const int id = gr_mixio_open_file(io, path, false);
    GrMixInInfo in;
    memset(&in, 0, sizeof in);
    for (int k = 0; k < 300 && gr_mixio_input(io, id, &in) && in.state == GR_MIXIO_OPENING; ++k) Sleep(10);
    printf("  file: %s, %d ch, %.1f kHz, slot %d (%ls)\n", in.state == GR_MIXIO_RUNNING ? "open" : "failed", in.channels, in.rate / 1000, in.slot, in.state == GR_MIXIO_RUNNING ? in.format : in.why);
    CHECK(in.state == GR_MIXIO_RUNNING && in.slot >= 0 && in.channels == 2 && in.rate == 44100.0, "a sound file opens as a channel");
    GrMixChParams p = { 0.0f, 0.0f, false, false, 1.0f };
    gr_mix_set(m, in.slot, &p);
    gr_mix_clip_play(m, in.slot, true, true);
    Sleep(500);
    gr_mix_meters(m, &mm);
    Sleep(1000);
    gr_mix_meters(m, &mm);
    GrMixChMeters cm;
    gr_mix_ch_meters(m, in.slot, &cm);
    printf("  playing: programme peak %.2f / %.2f dBFS, %.2f LUFS momentary, at %.2f s of %.2f s\n", mm.prog_db[0], mm.prog_db[1], mm.loud.momentary, cm.clip_pos, cm.clip_len);
    CHECK(fabs(mm.prog_db[0] + 6.02) < 0.1 && fabs(mm.prog_db[1] + 6.02) < 0.1, "the file is heard in the programme at its level");
    CHECK(fabs(cm.clip_len - 3.0) < 0.01 && cm.clip_pos > 1.2 && cm.clip_pos < 2.0, "and it plays at its own speed");
    Sleep(2000);
    gr_mix_ch_meters(m, in.slot, &cm);
    CHECK(cm.state == GR_MIX_ENDED, "it ends");
    gr_mixio_close_input(io, id);
    Sleep(100);
    CHECK(!gr_mixio_input(io, id, &in), "and closes");

    /* A long file: its first seconds held, the rest read as it plays; cued again it starts at once */
    CHECK(write_wav(path, 40), "a long test file is written");
    const int lg = gr_mixio_open_file(io, path, false);
    memset(&in, 0, sizeof in);
    for (int k = 0; k < 500 && gr_mixio_input(io, lg, &in) && in.state == GR_MIXIO_OPENING; ++k) Sleep(10);
    CHECK(in.state == GR_MIXIO_RUNNING && in.slot >= 0, "a long file opens");
    gr_mix_set(m, in.slot, &p);
    gr_mix_clip_play(m, in.slot, true, true);
    Sleep(11500);                                         /* past what is held */
    gr_mix_meters(m, &mm);
    Sleep(1500);
    gr_mix_meters(m, &mm);
    gr_mix_ch_meters(m, in.slot, &cm);
    double at, len;
    const bool on = gr_mix_clip_at(m, in.slot, &at, &len);
    printf("  long file: at %.2f s, programme peak %.2f dBFS, %u underruns\n", at, mm.prog_db[0], cm.underruns);
    CHECK(on && at > 12.5 && at < 14.0 && fabs(mm.prog_db[0] + 6.02) < 0.1 && cm.underruns == 0, "past its first seconds it goes on without a gap");
    gr_mix_clip_play(m, in.slot, true, true);
    Sleep(500);
    gr_mix_clip_at(m, in.slot, &at, &len);
    CHECK(at > 0.3 && at < 0.8, "cued again it starts at once");
    Sleep(11500);
    gr_mix_meters(m, &mm);
    Sleep(500);
    gr_mix_meters(m, &mm);
    gr_mix_ch_meters(m, in.slot, &cm);
    gr_mix_clip_at(m, in.slot, &at, &len);
    printf("  again: at %.2f s, programme peak %.2f dBFS, %u underruns\n", at, mm.prog_db[0], cm.underruns);
    CHECK(at > 12.0 && fabs(mm.prog_db[0] + 6.02) < 0.1 && cm.underruns == 0, "and goes on without a gap again");
    const double c0 = gr_clock_ms();
    gr_mixio_close_input(io, lg);
    for (int k = 0; k < 100 && gr_mixio_input(io, lg, &in); ++k) Sleep(5);
    Sleep(60);
    CHECK(gr_clock_ms() - c0 < 1000.0, "a file being read closes at once");

    /* Something pushed (a bus): heard, in time */
    const int pu = gr_mixio_open_push(io, 2, 48000.0, L"test");
    CHECK(pu >= 0 && gr_mixio_input(io, pu, &in) && in.state == GR_MIXIO_RUNNING && in.slot >= 0, "a pushed input opens");
    gr_mix_set(m, in.slot, &p);
    int64_t sent = 0;
    const GrTime t1 = gr_now();
    const double p0 = gr_clock_ms();
    while (gr_clock_ms() - p0 < 2500.0) {
        const int64_t due = gr_time_to_samples(gr_now() - t1, 48000);
        while (sent + 64 <= due) {
            float b[128];
            for (int i = 0; i < 64; ++i) b[2 * i] = b[2 * i + 1] = 0.25f * (float)sin(2.0 * 3.14159265358979 * 1000.0 * (double)(sent + i) / 48000.0);
            gr_mixio_push(io, pu, b, 64, t1 + gr_samples_to_time(sent + 63, 48000));
            sent += 64;
        }
        Sleep(1);
        if (gr_clock_ms() - p0 < 1500.0) gr_mix_meters(m, &mm);
    }
    gr_mix_meters(m, &mm);
    gr_mix_ch_meters(m, in.slot, &cm);
    printf("  pushed: programme peak %.2f dBFS, %.1f ms queued, %u underruns\n", mm.prog_db[0], cm.queue_ms, cm.underruns);
    CHECK(fabs(mm.prog_db[0] + 12.04) < 0.2 && cm.underruns == 0, "what is pushed is heard at its level, without a gap");

    gr_mixio_free(io);
    gr_mix_free(m);
    DeleteFileW(path);
    if (failures) printf("%d of %d checks FAILED\n", failures, checks); else printf("all %d checks ok\n", checks);
    return failures != 0;
}
