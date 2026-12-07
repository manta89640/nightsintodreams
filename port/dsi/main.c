/*
 * Development entry point until the game loop is ported: a boot check (DSi
 * mode and its 16 MB, the user's game files, timing a load), then the
 * landscape tile viewer. tools/dsi_run.py reads the result and a screenshot.
 */
#include <nds.h>
#include <stdlib.h>

#include "platform/platform.h"
#include "tileview.h"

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
    if (ok) {
        tileview_init();
        ok = tileview_open(0);
        for (int i = 0; ok && i < 3; i++) {   /* let the first frame reach the screen */
            tileview_frame();
            plat_frame_end();
        }
        if (ok)
            plat_capture_screen();
    }
    plat_log("\n%s\n", ok ? "Ready." : "Boot check failed.");
    plat_set_result(ok);

    while (plat_frame_end()) {
        if (plat_pad_pressed() & PAD_START)
            break;
        if (ok)
            tileview_frame();
    }
    return 0;
}
