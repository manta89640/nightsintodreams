/*
 * The normal ROM starts at the title: Start goes to the dream select,
 * leaving it alone to a demo. The tile viewer is retained in the check ROM.
 *
 * Built with BOOT_CHECK (make dsi-check) it first runs the boot check: DSi
 * mode and its 16 MB, the user's game files, a screenshot of the tile viewer
 * and of each stage's landscape with its polygon counts, the sound's and the
 * pacing's timings. tools/dsi_run.py reads the log and screenshots.
 */
#include <nds.h>
#include <stdio.h>
#include <stdlib.h>

#include "platform/platform.h"
#include "common/live.h"
#include "common/scores.h"
#include "common/sdiv.h"
#include "common/snd_stage.h"
#include "flight_view.h"
#include "frame.h"
#include "front.h"
#include "front_view.h"
#include "hud.h"
#include "landtex.h"
#include "music.h"
#include "view.h"

#define MAIN_PROGRAM      "0NIGHTS"
#define MAIN_PROGRAM_SIZE 447868 /* USA V1.000, see README.md */

/* Probes for the largest block malloc will hand out, to 256 KB. */
static size_t largest_alloc(void)
{
    size_t lo = 0, hi = 16u << 20;
    while (hi - lo > (256u << 10)) {
        size_t mid = lo + (hi - lo) / 2;
        void *p = malloc(mid);
        if (p) {
            free(p);
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return lo;
}

static bool load_main_program(void)
{
    long size = plat_file_size(MAIN_PROGRAM);
    if (size != MAIN_PROGRAM_SIZE) {
        plat_log("%s: size %ld, expected %d\n(wrong region or bad dump?)\n",
                 MAIN_PROGRAM, size, MAIN_PROGRAM_SIZE);
        return false;
    }
    uint8_t *buf = malloc(size);
    if (!buf)
        return false;
    uint64_t t0 = plat_time_us();
    long got = plat_file_read(MAIN_PROGRAM, buf, size);
    uint64_t us = plat_time_us() - t0;
    free(buf);
    if (got != size) {
        plat_log("%s: read failed\n", MAIN_PROGRAM);
        return false;
    }
    plat_log("%s: %ld bytes, %lu ms\n  (%lu KB/s)\n", MAIN_PROGRAM, got,
             (unsigned long)(us / 1000),
             (unsigned long)(us ? (uint64_t)got * 1000000 / 1024 / us : 0));
    return true;
}

/* What runs is one of the game's modes (game_mode_table, 0x06004214): the title, a demo,
 * the dream select, a dream, the lost night or the scores, each until it hands over to the
 * next. Select in a dream goes back to the dream select. */
enum mode { MODE_TITLE, MODE_DEMO, MODE_SELECT, MODE_DREAM, MODE_NIGHT_OVER, MODE_SCORES };

static bool run_title(enum mode *next)
{
    enum front_next to = FRONT_STAYS;
    if (!front_title_open())
        return false;
    while (to == FRONT_STAYS)
        to = front_title_frame();
    front_title_close();
    *next = to == FRONT_TO_DEMO ? MODE_DEMO : MODE_SELECT;
    return to != FRONT_OFF;
}

static bool open_dream(unsigned land, enum dream_from from)
{
    if (!landtex_load(land) || !landview_enter(from))
        return false;
    landview_music();
    landview_pace_reset();
    front_view_light(0);
    return true;
}

static bool run_demo(enum mode *next)
{
    if (!open_dream(front_next_demo(), DREAM_DEMO))
        return false;
    while (plat_frame_end() && !landview_demo_over() && !(plat_pad_pressed() & PAD_START)) {
        music_frame();
        landview_frame(0, 0, NULL);
    }
    music_stop();
    *next = MODE_TITLE;
    return true;
}

#ifdef BOOT_CHECK
/* How long the music takes to make: a second of the exact player
 * (port/common/snd.c), which the DSi can't afford, then the fast renderer on
 * every stage's song at the DS mixer's rate and at two thirds of it (MUSIC_TIMER
 * 512 and 768), as milliseconds of ARM9 per second of music: the mean, and the
 * busiest second; then at the first rate with every sound effect of the stage
 * played over the song (snd_stage_effect_script); then the hybrid the DSi
 * plays, its ordinary voices handed to 14 hardware channels (snd_hw.h), without
 * and with the effects, and for those two the voices' events a second, the
 * notes started on a channel, those on a channel taken from another voice, and
 * the notes left to the mix, and where the time goes (snd_fast_profile, ms a
 * second): blocks' bookkeeping, hardware voices, FM at the SCSP's rate and
 * brought to the output rate, ordinary voices mixed, the effect. The sums are
 * of the samples of the first and the
 * third, and are what tools/snd_render.py --fast (with --effects) prints for
 * the same sound. */
static bool sound_check(void)
{
    static const char *const stems[] = { "FORE", "ALPS", "MAG", "SEA", "RUBB", "SNOW" };
    static const unsigned rates[] = { 16756991 / 512, 16756991 / 768 };
    static struct snd_stage stage;
    static struct snd_fast fast;
    static int16_t buf[2 * 1024];
    static struct snd_command cmd[256];
    static struct snd_hw hw;
    static const uint8_t channels[] = { 0, 1, 2, 3, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
    enum { SECONDS = 8 };

    if (!snd_stage_load(&stage, "ALPS", 0) || !snd_stage_start(&stage, &fast.song)) {
        plat_log("Sound: can't load ALPS\n");
        return false;
    }
    uint64_t t0 = plat_time_us();
    for (unsigned done = 0; done < SND_RATE; done += 1024)
        snd_render(&fast.song, buf, SND_RATE - done < 1024 ? SND_RATE - done : 1024);
    plat_log("\nSound: 1 s of ALPS takes\n%lu ms played exactly\n", (unsigned long)((plat_time_us() - t0) / 1000));
    snd_stage_free(&stage);

    plat_log("Fast: ms per second, mean and\nworst of %u s, at %u, %u Hz,\nat %u with effects; hybrid\n"
             "without and with them\n", SECONDS, rates[0], rates[1], rates[0]);
    for (unsigned i = 0; i < sizeof stems / sizeof stems[0]; i++) {
        uint32_t sum[2] = { 0, 0 };
        struct snd_hw_stats st[2];
        struct snd_fast_profile pf[2];
        if (!snd_stage_load(&stage, stems[i], 0))
            return false;
        unsigned ncmd = snd_stage_effect_script(&stage, cmd, sizeof cmd / sizeof cmd[0]);
        plat_log("%-4s", stems[i]);
        for (unsigned r = 0; r < 5; r++) {
            uint32_t total = 0, worst = 0, rate = rates[r == 1 ? 1 : 0];
            unsigned next = r == 2 || r == 4 ? 0 : ncmd;
            if (!snd_stage_start_fast(&stage, &fast, rate))
                return false;
            if (r >= 3) {
                if (!snd_hw_init(&hw, &stage.banks, stage.words, channels, sizeof channels))
                    return false;
                hw.sends = true;
                fast.hw = &hw;
                fast.fm_half = true;
                snd_fast_effect_half(&fast);
                memset(&snd_fast_profile, 0, sizeof snd_fast_profile);
                snd_fast_clock = cpuGetTiming;
            }
            for (unsigned sec = 0; sec < SECONDS; sec++) {
                uint32_t us = 0;
                for (unsigned done = 0; done < rate;) {
                    uint32_t at = sec * rate + done, n = rate - done < 1024 ? rate - done : 1024;
                    for (; next < ncmd && (uint64_t)cmd[next].at * rate / SND_RATE <= at; next++) {
                        if (cmd[next].op == 1)
                            snd_effect_start(&fast.song, cmd[next].ctl, cmd[next].bank, cmd[next].song);
                        else
                            snd_effect_stop(&fast.song, cmd[next].ctl);
                    }
                    if (next < ncmd && (uint64_t)cmd[next].at * rate / SND_RATE - at < n)
                        n = (uint32_t)((uint64_t)cmd[next].at * rate / SND_RATE - at);
                    t0 = plat_time_us();
                    snd_fast_render(&fast, buf, n);
                    us += (uint32_t)(plat_time_us() - t0);
                    for (unsigned k = 0; k < n * 2 && (r == 0 || r == 2); k++)
                        sum[r / 2] = sum[r / 2] * 31 + (uint16_t)buf[k];
                    for (struct snd_hw_event e; r >= 3 && snd_hw_next(&hw, UINT32_MAX, &e);)
                        ;
                    done += n;
                }
                total += us;
                if (us > worst)
                    worst = us;
            }
            plat_log(" %3lu %3lu", (unsigned long)(total / SECONDS / 1000), (unsigned long)(worst / 1000));
            if (r >= 3) {
                st[r - 3] = hw.stats;
                pf[r - 3] = snd_fast_profile;
                snd_fast_clock = NULL;
                snd_hw_free(&hw);
            }
        }
        plat_log("\n     %08lx %08lx\n", (unsigned long)sum[0], (unsigned long)sum[1]);
        for (unsigned k = 0; k < 2; k++) {
#define MS(x) ((unsigned long)((uint64_t)(x) * 1000 / BUS_CLOCK / SECONDS))
            plat_log("     %lu/s %lu %lu %lu\n", (unsigned long)(st[k].events / SECONDS), (unsigned long)st[k].starts,
                     (unsigned long)st[k].taken, (unsigned long)st[k].mixed);
            plat_log("     %lu %lu %lu+%lu %lu %lu\n", MS(pf[k].slots), MS(pf[k].hardware), MS(pf[k].careful),
                     MS(pf[k].careful_out), MS(pf[k].plain), MS(pf[k].effect));
#undef MS
        }
        snd_stage_free(&stage);
    }

    /* The two effects that cost most in the demos (control 4, bank 1, songs
     * 31 and 32), each started over ALPS's song in the hybrid: ms of ARM9 in
     * each of the first 4 seconds, and where the time went. */
    for (unsigned song = 31; song <= 32; song++) {
        if (!snd_stage_load(&stage, "ALPS", 0) || !snd_stage_start_fast(&stage, &fast, rates[0]) ||
            !snd_hw_init(&hw, &stage.banks, stage.words, channels, sizeof channels))
            return false;
        hw.sends = true;
        fast.hw = &hw;
        fast.fm_half = true;
        snd_fast_effect_half(&fast);
        memset(&snd_fast_profile, 0, sizeof snd_fast_profile);
        snd_fast_clock = cpuGetTiming;
        snd_effect_start(&fast.song, 4, 1, song);
        plat_log("FX %u:", song);
        for (unsigned sec = 0; sec < 4; sec++) {
            uint32_t us = 0;
            for (unsigned done = 0; done < rates[0]; done += 1024) {
                t0 = plat_time_us();
                snd_fast_render(&fast, buf, rates[0] - done < 1024 ? rates[0] - done : 1024);
                us += (uint32_t)(plat_time_us() - t0);
                for (struct snd_hw_event e; snd_hw_next(&hw, UINT32_MAX, &e);)
                    ;
            }
            plat_log(" %lu", (unsigned long)(us / 1000));
        }
#define MS(x) ((unsigned long)((uint64_t)(x) * 1000 / BUS_CLOCK / 4))
        plat_log("\n  %lu %lu %lu+%lu %lu %lu; mixed %lu\n", MS(snd_fast_profile.slots), MS(snd_fast_profile.hardware),
                 MS(snd_fast_profile.careful), MS(snd_fast_profile.careful_out), MS(snd_fast_profile.plain),
                 MS(snd_fast_profile.effect), (unsigned long)hw.stats.mixed);
#undef MS
        snd_fast_clock = NULL;
        snd_hw_free(&hw);
        snd_stage_free(&stage);
    }
    return true;
}

/* The music as the viewers play it: a second of a song through the console's
 * sound channels, rendered a frame at a time. */
static bool music_check(void)
{
    struct music_stats st;
    unsigned total = 0, worst = 0;
    enum { FRAMES = 60 };
    if (!music_play("ALPS"))
        return false;
    for (unsigned i = 0; i < FRAMES; i++) {
        plat_frame_end();
        music_frame();
        music_get_stats(&st);
        total += st.render_us;
        if (st.render_us > worst)
            worst = st.render_us;
    }
    bool sounding = music_sounding();
    plat_log("Music: ALPS on two channels,\n%s; %u us a frame,\n%u at most, %u skips,\n%u ms ahead; voices: %u events\n"
             "%u us, %lu notes, %lu taken\n",
             sounding ? "playing" : "NOT PLAYING", total / FRAMES, worst, st.skips, st.ahead * 1000 / MUSIC_RATE,
             st.events, st.events_us, (unsigned long)st.voices.starts, (unsigned long)st.voices.taken);
    music_stop();
    return sounding && !st.skips;
}

/* The ARM9's divider against C's 64-bit division, on the kinds of operands
 * the projections use and on ones that saturate. */
static bool divider_check(void)
{
    enum { CASES = 20000 };
    uint32_t x = 0x12345678;
    unsigned bad = 0;
    for (unsigned i = 0; i < CASES; i++) {
        x = x * 1664525u + 1013904223u;
        uint32_t y = x * 22695477u + 1;
        int64_t num = (int64_t)(int32_t)x << (i % 33);
        int32_t den = (int32_t)(y >> (i % 31));
        if (den == 0 || (num == INT64_MIN && den == -1))
            continue;
        int64_t q = num / den;
        int32_t want = q > INT32_MAX ? INT32_MAX : q < INT32_MIN ? INT32_MIN : (int32_t)q;
        if (sdiv64_sat(num, den) != want)
            bad++;
    }
    plat_log("Divider: %u of %u differ\n", bad, (unsigned)CASES);
    return bad == 0;
}

/* Frames for a new scene to reach the screen before it is captured. */
#define SETTLE_FRAMES 3
/* The demo tick each landscape is captured at: the child is walking, and the
 * port still matches the game (docs/game.md). */
#define CAPTURE_TICK 300
#define FLIGHT_TICK 1200         /* NiGHTS flying in every demo */

/* The viewer as it runs: two seconds of a stage's demo from a given tick,
 * with its music, paced by real time. The game should keep 60 ticks a second
 * whatever the picture rate, and the music should never run dry (skips). */
/* make dsi PACE_SOAK=1: each stage's whole demo, a minute, instead of two seconds.
 * make dsi LIVE_SOAK=1: 40 seconds of live flight in each dream. */
#ifdef PACE_SOAK
#define PACE_VBLANKS 3560
#elif defined LIVE_SOAK
#define PACE_VBLANKS 2400
#else
#define PACE_VBLANKS 120
#endif

static bool pace_run(unsigned land, unsigned from_tick, const char *name, bool live)
{
    enum { FRAMES = PACE_VBLANKS };
    if (!landtex_load(land) || !landview_enter(live ? DREAM_IN_FLIGHT : DREAM_DEMO))
        return false;
    landview_advance(from_tick);
    landview_music();
    landview_pace_reset();
    struct music_stats ms0, ms1;
    music_get_stats(&ms0);
    frame_idle_meter(true);
    uint64_t t0 = plat_time_us(), worst = 0;
    for (unsigned i = 0; i < FRAMES; i++) {
        uint64_t a = plat_time_us();
        plat_frame_end();
        music_frame();          /* the music renders on a thread of its own: its time is in its stats */
        uint32_t keys = live ? PAD_RIGHT | (i % 150 < 45 ? PAD_A : 0) : 0;
        landview_frame(keys, i % 150 == 0 ? keys : 0, NULL);
        uint64_t loop = plat_time_us() - a;
        if (loop > worst)
            worst = loop;
    }
    music_get_stats(&ms1);
    unsigned ticks, frames;
    landview_pace_stats(&ticks, &frames);
    unsigned ms = (unsigned)((plat_time_us() - t0) / 1000);
    frame_idle_meter(false);
    unsigned idle_ms = (unsigned)(frame_idle_us() / 1000);
    music_stop();
    unsigned t_ms, r_ms, d_ms, s_ms;
    landview_pace_times(&t_ms, &r_ms, &d_ms, &s_ms);
    plat_log("%s@%u: %u t/s %u pic/s, music %u skips %u\n", name, from_tick, ticks * 1000 / ms,
             frames * 1000 / ms, (ms1.render_total_us - ms0.render_total_us) / 1000, ms1.skips - ms0.skips);
    (void)worst; (void)t_ms; (void)r_ms; (void)d_ms; (void)s_ms;
    /* A picture whose list is ready two or more vblanks after its frame
     * started is late: it stutters. The first few after a stage starts are
     * counted apart. */
    enum { SETTLE = 8 };
    const struct landview_frame_rec *log;
    unsigned n = landview_frame_log(&log), late = 0, early_late = 0, shown = 0;
    for (unsigned i = 0; i < n && i < SETTLE; i++)
        early_late += log[i].vblanks >= 2;
    (void)late;
    const struct landview_frame_rec *w = landview_worst();
    for (unsigned i = 0; i < LANDVIEW_WORST && w[i].vblanks; i++)
        plat_log(" t%u %uvb%s: %upr tk%u te%u dr%u mu%u sky%u/%u\n", w[i].tick, w[i].vblanks,
                 w[i].skips ? " SKIP" : "", w[i].pairs, w[i].ticks_us / 1000, w[i].terrain_us / 1000,
                 w[i].draw_us / 1000, w[i].music_us / 1000, w[i].sky_us / 1000, w[i].sky_fills);
    unsigned pictures, all_late, late_vb;
    landview_late(&pictures, &all_late, &late_vb);
    (void)shown;
    plat_log(" late %u/%u (+%u/%u at start), idle %u%%\n", all_late, pictures, early_late,
             n < SETTLE ? n : SETTLE, idle_ms * 100 / ms);
    return ticks * 1000u >= ms * 57u;       /* within 5% of 60 a second */
}

static bool pace_check(void)
{
#ifdef LIVE_SOAK
    static const char *const dreams[LANDTEX_STAGES] = { "FORE", "ALPS", "MAG", "SEA", "RUBB", "SNOW" };
    bool kept = true;
    view_init();
    plat_log("Live flight, %u s each:\n", PACE_VBLANKS / 60);
    for (unsigned s = 0; s < LANDTEX_STAGES; s++)
        kept &= pace_run(s, 0, dreams[s], true);
    return kept;
#endif
#ifdef PACE_SOAK
    static const struct { unsigned land, tick; const char *name; } runs[] = {
        { 0, 0, "FORE" }, { 1, 0, "ALPS" }, { 3, 0, "SEA" }, { 4, 0, "RUBB" }, { 5, 0, "SNOW" }, { 2, 0, "MAG" },
    };
#else
    static const struct { unsigned land, tick; const char *name; } runs[] = {
        { 0, 0, "FORE" }, { 0, 1500, "FORE" }, { 1, 1000, "ALPS" },
        { 3, 1200, "SEA" }, { 5, 1200, "SNOW" }, { 2, 1200, "MAG" },
    };
#endif
    plat_log("Pace (2 s each, ms):\n");
    bool ok = true;

    for (unsigned i = 0; i < sizeof runs / sizeof runs[0]; i++)
        ok &= pace_run(runs[i].land, runs[i].tick, runs[i].name, false);
    ok &= pace_run(0, 0, "Live", true);
    hud_capture("panel");
    struct dream_result r = { .end = DREAM_CLEAR, .stage = 0, .total = 17340, .mare_points = { 5210, 4080, 3050, 5000 } };
    struct score_view v;
    front_add_result(&r, &v);
    uint64_t start = plat_time_us();
    landview_scores(&v, false);
    plat_log("Scores: a page %lu us\n", (unsigned long)(plat_time_us() - start));
    hud_capture("scores");
    landview_scores(&v, true);
    hud_capture("mares");
    return ok;
}

/* Run the same live stage setup used at boot, with steering and dash input. */
static bool live_check(void)
{
    for (unsigned s = 0; s < LANDTEX_STAGES; ++s) {
        if (!landtex_load(s) || !landview_enter(DREAM_IN_FLIGHT))
            return false;
        struct landview_stats st;
        char label[12];
        unsigned peak_polys = 0, peak_verts = 0;
        for (unsigned i = 0; i < 180; ++i) {
            landview_frame(PAD_RIGHT | (i < 45 ? PAD_A : 0), i == 0 ? PAD_A : 0, &st);
            if (st.ds_polygons > peak_polys) peak_polys = st.ds_polygons;
            if (st.ds_vertices > peak_verts) peak_verts = st.ds_vertices;
            if (st.commands > FLIGHT_QUADS || peak_polys >= 2048 || peak_verts >= 6144) {
                plat_log("Live %u: geometry full at %u (%u commands, %u/%u)\n",
                         s, i, st.commands, peak_polys, peak_verts);
                return false;
            }
            if (st.missing) {
                plat_log("Live %u: %u missing at %u\n", s, st.missing, i);
                return false;
            }
            if (s == 0 && i == 15) plat_capture_screen("takeoff");
            if (i == 179) {
                snprintf(label, sizeof label, "play_%s", landtex_name(s));
                plat_capture_screen(label);
                plat_log("%s %u commands, peak %u polys / %u verts\n",
                         label, st.commands, peak_polys, peak_verts);
            }
        }
    }
    return true;
}

/* The title left alone, as at boot: its demo from start to end, and the title again. */
static bool mode_check(void)
{
    enum mode mode;
    uint64_t t0 = plat_time_us();
    if (!run_title(&mode) || mode != MODE_DEMO)
        return false;
    uint64_t t1 = plat_time_us();
    if (!run_demo(&mode) || mode != MODE_TITLE)
        return false;
    uint64_t t2 = plat_time_us();
    if (!front_check())
        return false;
    plat_log("Modes: title %lu ms, demo of %s %lu ms,\ntitle again\n", (unsigned long)((t1 - t0) / 1000),
             landtex_name(landtex_stage()), (unsigned long)((t2 - t1) / 1000));
    return true;
}

static bool self_check(void)
{
#ifdef LIVE_SOAK
    return pace_check();
#endif
    view_init();
    if (!landtex_load(0))
        return false;
    tileview_enter();
    for (int i = 0; i < SETTLE_FRAMES; i++) {
        tileview_frame(0);
        plat_frame_end();
    }
    plat_capture_screen("tiles");
    if (!mode_check()) return false;
    front_view_light(0);
    if (!live_check()) return false;

    plat_log("\nLandscape: VDP1 cmds (untextured),\nDS polys/verts, render+draw us\n");
    for (unsigned s = 0; s < LANDTEX_STAGES; s++) {
        struct landview_stats st;
        char label[12];
        if (!landtex_load(s) || !landview_enter(DREAM_DEMO))
            return false;
        landview_advance(CAPTURE_TICK - SETTLE_FRAMES);
        for (int i = 0; i < SETTLE_FRAMES; i++) {
            landview_frame(0, 0, &st);
            plat_frame_end();
        }
        snprintf(label, sizeof label, "land_%s", landtex_name(s));
        plat_capture_screen(label);
        plat_log("%-5s %3u(%u) %3u/%4u %5u+%u\n", landtex_name(s), st.commands, st.missing,
                 st.ds_polygons, st.ds_vertices, st.render_us, st.draw_us);
        if (st.missing)
            return false;
        /* and in flight, which the profile below is of */
        landview_advance(FLIGHT_TICK - CAPTURE_TICK - SETTLE_FRAMES);
        for (int i = 0; i < SETTLE_FRAMES; i++) {
            landview_frame(0, 0, &st);
            plat_frame_end();
        }
        snprintf(label, sizeof label, "fly_%s", landtex_name(s));
        plat_capture_screen(label);
        plat_log(" flight %3u(%u) %3u/%4u %5u+%u\n", st.commands, st.missing,
                 st.ds_polygons, st.ds_vertices, st.render_us, st.draw_us);
        if (st.missing)
            return false;
        struct landview_profile pr;
        landview_profile(&pr);
        /* ARM9 cycles (4 bus cycles) per quad / per body command */
        plat_log(" prof %u quads: render %u, convert %u; %u body cmds: %u\n", pr.quads,
                 pr.terrain_render * 4 / (pr.quads ? pr.quads : 1),
                 pr.terrain_convert * 4 / (pr.quads ? pr.quads : 1), pr.model_cmds,
                 pr.model_convert * 4 / (pr.model_cmds ? pr.model_cmds : 1));
        plat_log(" terrain us: %u %u %u %u %u %u %u\n", pr.phase[0] * 30 / 1000, pr.phase[1] * 30 / 1000,
                 pr.phase[2] * 30 / 1000, pr.phase[3] * 30 / 1000, pr.phase[4] * 30 / 1000,
                 pr.phase[5] * 30 / 1000, pr.phase[6] * 30 / 1000);
        plat_log(" %u patches, %u verts (%u cyc), %u cand quads (%u cyc)\n", pr.patches, pr.verts,
                 pr.phase[4] * 4 / (pr.verts ? pr.verts : 1), pr.cand_quads,
                 pr.phase[5] * 4 / (pr.cand_quads ? pr.cand_quads : 1));
    }
    if (!landtex_load(0) || !landview_enter(DREAM_DEMO))
        return false;
    return divider_check() && sound_check() && music_check() && pace_check();
}

#endif /* BOOT_CHECK */

#ifdef CAPTURE_SERIES
/* make dsi CAPTURE_SERIES=<landscape>: in place of the boot check, screenshots
 * of one stage's demo after ticks SERIES_FIRST, + SERIES_STEP, ... (ticks that
 * draw), named t<tick>, for tools/parity_frames.py to set beside the game's. */
#ifndef SERIES_FIRST
#define SERIES_FIRST 299
#define SERIES_STEP 150
#define SERIES_FRAMES 22
#endif
static bool series_check(void)
{
    view_init();
    if (!landtex_load(CAPTURE_SERIES) || !landview_enter(DREAM_DEMO))
        return false;
    unsigned done = 0;
    for (unsigned k = 0; k < SERIES_FRAMES; k++) {
        unsigned upto = SERIES_FIRST + 1 + k * SERIES_STEP;     /* ticks run by then */
        struct landview_stats st;
        char label[12];
        landview_advance(upto - done - SETTLE_FRAMES);
        for (int i = 0; i < SETTLE_FRAMES; i++) {
            landview_frame(0, 0, &st);
            plat_frame_end();
        }
        done = upto;
        snprintf(label, sizeof label, "t%04u", upto - 1);
        plat_capture_screen(label);
        plat_log("%s %u %u\n", label, st.terrain_quads, st.commands);    /* terrain quads, all commands */
    }
    plat_log("%s: %u frames\n", landtex_name(CAPTURE_SERIES), SERIES_FRAMES);
    return true;
}
#endif

#ifndef BOOT_CHECK
static unsigned chosen;                  /* the dream to run, a landtex.h number */

static bool run_select(enum mode *next)
{
    enum select_next to = SELECT_STAYS;
    if (!front_select_open())
        return false;
    while (to == SELECT_STAYS)
        to = front_select_frame(&chosen);
    front_select_close();
    if (to == SELECT_TO_DREAM)
        front_save();                    /* the dream chosen */
    *next = to == SELECT_TO_DREAM ? MODE_DREAM : MODE_TITLE;
    return to != SELECT_OFF;
}

static struct score_view result;         /* of the last dream done */

static bool run_dream(enum mode *next)
{
    enum { CLEAR_FOR = 180 };            /* vblanks until the scores come by themselves */
    unsigned clear_at = 0;
    if (!open_dream(chosen, DREAM_FROM_START))
        return false;
    while (plat_frame_end()) {
        uint32_t pressed = plat_pad_pressed();
        if (pressed & PAD_Z) {
            music_stop();
            *next = MODE_SELECT;
            return true;
        }
        struct dream_result r;
        landview_result(&r);
        if (r.end == DREAM_CLEAR && !clear_at)
            clear_at = frame_vblanks();
        if (r.end == DREAM_NIGHT_OVER ||
            (r.end == DREAM_CLEAR && ((pressed & PAD_START) || frame_vblanks() - clear_at > CLEAR_FOR))) {
            music_stop();
            if (r.end == DREAM_CLEAR) {
                front_add_result(&r, &result);
                front_save();
            }
            *next = r.end == DREAM_CLEAR ? MODE_SCORES : MODE_NIGHT_OVER;
            return true;
        }
        music_frame();
        landview_frame(plat_pad_held(), pressed, NULL);
    }
    return false;
}

static bool run_night_over(enum mode *next)
{
    if (!front_over_open())
        return false;
    while (front_over_frame())
        ;
    front_over_close();
    *next = MODE_SELECT;
    return true;
}

/* func_0602B500's end: the dream's demo, and the table with it. A or Y turns the page. */
static bool run_scores(enum mode *next)
{
    if (!open_dream(chosen, DREAM_DEMO))
        return false;
    bool by_mare = false;
    landview_scores(&result, by_mare);
    landview_pace_reset();
    *next = MODE_SELECT;
    while (plat_frame_end() && !landview_demo_over()) {
        uint32_t pressed = plat_pad_pressed();
        if (pressed & PAD_START) {
            if (plat_pad_held() & PAD_A)
                *next = MODE_DREAM;
            break;
        }
        if (pressed & (PAD_A | PAD_C)) {
            by_mare = !by_mare;
            landview_scores(&result, by_mare);
        }
        music_frame();
        landview_frame(0, 0, NULL);
    }
    music_stop();
    return true;
}

static bool play_game(void)
{
    static bool (*const run[])(enum mode *next) = {
        [MODE_TITLE] = run_title, [MODE_DEMO] = run_demo, [MODE_SELECT] = run_select,
        [MODE_DREAM] = run_dream, [MODE_NIGHT_OVER] = run_night_over, [MODE_SCORES] = run_scores,
    };
    enum mode mode = MODE_TITLE;
    while (run[mode](&mode))
        ;
    return false;
}

#endif

int main(void)
{
    bool ok = plat_init();

    plat_log("NiGHTS into Dreams... port\n\n");
    if (!isDSiMode()) {
        plat_log("Not running in DSi mode.\nThis build needs a DSi, a 3DS\n"
                 "(TWiLight Menu++), or melonDS\nset to DSi.\n");
        ok = false;
    } else {
        plat_log("DSi mode: yes\nLargest malloc: %u KB\n",
                 (unsigned)(largest_alloc() >> 10));
    }

    if (ok) {
        plat_log("Files: %s\n", plat_data_root());
        ok = load_main_program();
    }
#if defined CAPTURE_SERIES
    (void)self_check;
    if (ok)
        ok = series_check();
#elif defined BOOT_CHECK
    if (ok)
        ok = self_check();
#else
    if (ok) {
        view_init();
        ok = play_game();
    }
#endif
    if (!ok) plat_log("Can't start.\n");
    plat_set_result(ok);

    while (plat_frame_end())
        ;
    return 0;
}
