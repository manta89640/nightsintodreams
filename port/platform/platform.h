/*
 * What the ported game code needs from the machine it runs on. Each backend
 * (port/dsi/, later the 3DS and PC builds) implements this file and nothing
 * Saturn-specific leaks past it.
 *
 * Game files are never bundled: every backend reads them from the user's own
 * extracted copy (`make setup` output, extracted/<region>/files/).
 */
#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Digital pad. Bits follow the Saturn pad so the game's input code ports as is. */
enum {
    PAD_RIGHT = 1 << 15,
    PAD_LEFT  = 1 << 14,
    PAD_DOWN  = 1 << 13,
    PAD_UP    = 1 << 12,
    PAD_START = 1 << 11,
    PAD_A     = 1 << 10,
    PAD_C     = 1 << 9,
    PAD_B     = 1 << 8,
    PAD_R     = 1 << 7,
    PAD_X     = 1 << 6,
    PAD_Y     = 1 << 5,
    PAD_Z     = 1 << 4,
    PAD_L     = 1 << 3,
};

/* Brings up video, input and storage. Returns false (after logging why) if the
 * game files can't be found. */
bool plat_init(void);

/* Files by their name on the disc, e.g. "0NIGHTS" or "GTXALPS.PRS".
 * plat_file_size returns -1 if the file is missing; plat_file_read returns the
 * number of bytes read, or -1 on error, and never writes past max. */
long plat_file_size(const char *name);
long plat_file_read(const char *name, void *dst, size_t max);

/* The player's own files, e.g. "save.bin", on something that keeps them; at most 4 KB each.
 * Reading returns the bytes read, or -1. A write that fails or is cut short leaves the last
 * one there. False without such a place: the ROM alone keeps nothing. */
long plat_save_read(const char *name, void *dst, size_t max);
bool plat_save_write(const char *name, const void *src, size_t size);

/* Where the files were found, for messages. */
const char *plat_data_root(void);

/* Held buttons as PAD_* bits, sampled once per plat_frame_end. */
uint32_t plat_pad_held(void);
uint32_t plat_pad_pressed(void);

/* Waits for the end of the frame. Returns false when the system asks the
 * program to quit (power button, lid close on some systems). */
bool plat_frame_end(void);

uint64_t plat_time_us(void);

void plat_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Tells a test harness watching the program (tools/dsi_run.py) that a
 * self-check finished. Does nothing for players. */
void plat_set_result(bool ok);

/* Captures the next displayed frame of the main screen for the test harness,
 * which saves it as <label>.png. Keeps the first 8; labels up to 11 characters. */
void plat_capture_screen(const char *label);
/* Set by whatever keeps a background in the capture's VRAM bank: the capture
 * then takes the 3D layer alone and this draws the backgrounds under it
 * (pixels with bit 15 clear are where the 3D layer is transparent). */
/* Or a picture made some other way: room for 256x192 dots, NULL if there is none; then done. */
uint16_t *plat_new_shot(const char *label);
void plat_shot_done(void);
void plat_set_capture_compose(void (*compose)(uint16_t *pixels, const uint16_t *solid));

#endif
