/*
 * Development entry point until the game loop is ported: a boot check (DSi
 * mode and its 16 MB, the user's game files, timing a load), a screenshot of
 * the tile viewer and of each stage's landscape with its polygon counts, then
 * the viewers. tools/dsi_run.py reads the log and screenshots.
 */
#include <nds.h>
#include <stdio.h>
#include <stdlib.h>

#include "platform/platform.h"
#include "common/snd_stage.h"
#include "landtex.h"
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

/* How long the exact sound player (port/common/snd.c) takes for a second of
 * music, before any DSi-specific backend exists. */
static bool sound_check(void)
{
    static struct snd_stage stage;
    static struct snd_song song;
    static int16_t buf[2 * 1024];
    if (!snd_stage_load(&stage, "ALPS", 0) || !snd_stage_start(&stage, &song)) {
        plat_log("Sound: can't load ALPS\n");
        return false;
    }
    uint64_t t0 = plat_time_us();
    for (unsigned done = 0; done < SND_RATE; done += 1024) {
        unsigned n = SND_RATE - done < 1024 ? SND_RATE - done : 1024;
        snd_render(&song, buf, n);
    }
    uint64_t us = plat_time_us() - t0;
    song.no_effect = true;
    t0 = plat_time_us();
    for (unsigned done = 0; done < SND_RATE; done += 1024) {
        unsigned n = SND_RATE - done < 1024 ? SND_RATE - done : 1024;
        snd_render(&song, buf, n);
    }
    uint64_t dry = plat_time_us() - t0;
    plat_log("\nSound: 1 s of ALPS takes %lu ms\n(%lu ms without the DSP)\n",
             (unsigned long)(us / 1000), (unsigned long)(dry / 1000));
    snd_stage_free(&stage);
    return true;
}

/* Frames for a new scene to reach the screen before it is captured. */
#define SETTLE_FRAMES 3

static bool self_check(void)
{
    view_init();
    if (!landtex_load(0))
        return false;
    tileview_enter();
    for (int i = 0; i < SETTLE_FRAMES; i++) {
        tileview_frame(0);
        plat_frame_end();
    }
    plat_capture_screen("tiles");

    plat_log("\nLandscape: VDP1 cmds (untextured),\nDS polys/verts, render+draw us\n");
    for (unsigned s = 0; s < LANDTEX_STAGES; s++) {
        struct landview_stats st;
        char label[12];
        if (!landtex_load(s))
            return false;
        landview_enter();
        for (int i = 0; i < SETTLE_FRAMES; i++) {
            landview_frame(0, 0, &st);
            plat_frame_end();
        }
        snprintf(label, sizeof label, "land_%s", landtex_name(s));
        plat_capture_screen(label);
        plat_log("%-5s %3u(%u) %3u/%4u %5u+%u\n", landtex_name(s), st.commands, st.missing,
                 st.ds_polygons, st.ds_vertices, st.render_us, st.draw_us);
    }
    landtex_load(0);
    landview_enter();
    return sound_check();
}

int main(void)
{
    bool ok = plat_init();

    plat_log("NiGHTS into Dreams... port\nDSi boot check\n\n");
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
    if (ok)
        ok = self_check();
    plat_log("\n%s\n", ok ? "Ready." : "Boot check failed.");
    plat_set_result(ok);

    bool land = true;
    while (ok && plat_frame_end()) {
        if (plat_pad_pressed() & PAD_START) {
            land = !land;
            if (land)
                landview_enter();
            else
                tileview_enter();
        }
        if (land)
            landview_frame(plat_pad_held(), plat_pad_pressed(), NULL);
        else
            tileview_frame(plat_pad_pressed());
    }
    return 0;
}
