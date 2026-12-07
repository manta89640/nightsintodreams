#include <nds.h>
#include <string.h>

#include "common/sfx.h"
#include "common/snd_stage.h"
#include "music.h"
#include "platform/platform.h"

/* Two channels, hard left and hard right, loop over a buffer each. The ARM9
 * keeps rendering ahead of where they play. Nothing tells it where that is,
 * but they run off the clock the system tick does, a whole number of ticks to
 * a frame, so it counts.
 * The game's sound effects go into the same renderer as it asks for them, so
 * they are heard once what is rendered ahead has played: it renders twice the
 * longest of the last few frames ahead, from a thirtieth of a second to an
 * eighth. */
#define RING        16384       /* frames in each channel's buffer: half a second at the mixer's rate */
#define AHEAD_MIN   (MUSIC_RATE / 30)   /* frames kept rendered ahead of the channels */
#define AHEAD_MAX   (MUSIC_RATE / 8)
#define CHUNK       512
#define TICKS       (MUSIC_TIMER * 2 / 64)      /* system ticks, of 64 system clocks, to a frame */
#define CHANNEL     4           /* and the next: plain PCM channels, not the capture or PSG ones */
#define BOTH        (3u << CHANNEL)

_Static_assert(SOUND_CLOCK / MUSIC_TIMER == MUSIC_RATE && MUSIC_TIMER % 32 == 0 && TICK_FREQ == SYSTEM_CLOCK / 64,
               "the channels' rate");

static int16_t ring[2][RING] ALIGN(32);     /* the ARM7 reads these: whole cache lines */
static struct snd_stage stage;
static struct snd_fast fast;
static bool playing;
static u64 started;             /* the tick the channels started on */
static u32 rendered;            /* frames since then */
static u32 last_played, longest[4];     /* where the channels were last frame; the last frames' lengths */
static struct music_stats stats;

static void effect_play(void *user, unsigned ctl, unsigned bank, unsigned song)
{
    (void)user;
    snd_effect_start(&fast.song, ctl, bank, song);
}

static void effect_stop(void *user, unsigned ctl)
{
    (void)user;
    snd_effect_stop(&fast.song, ctl);
}

static const struct sfx_sink effects = { effect_play, effect_stop, NULL };

/* Frames to keep rendered ahead, from how long the last few frames took. */
static u32 ahead(u32 played)
{
    u32 most = played - last_played;
    last_played = played;
    memmove(longest + 1, longest, sizeof longest - sizeof longest[0]);
    longest[0] = most;
    for (unsigned i = 1; i < 4; i++)
        if (longest[i] > most)
            most = longest[i];
    most *= 2;
    return most < AHEAD_MIN ? AHEAD_MIN : most > AHEAD_MAX ? AHEAD_MAX : most;
}

/* Renders up to the frame numbered `until` into the rings. */
static void render(u32 until)
{
    static int16_t chunk[CHUNK * 2];
    while ((s32)(until - rendered) > 0) {
        u32 at = rendered & (RING - 1), n = until - rendered;
        if (n > CHUNK)
            n = CHUNK;
        if (n > RING - at)
            n = RING - at;
        snd_fast_render(&fast, chunk, n);
        for (u32 i = 0; i < n; i++) {
            ring[0][at + i] = chunk[i * 2];
            ring[1][at + i] = chunk[i * 2 + 1];
        }
        /* out of the ARM9's cache, where the ARM7 doesn't look */
        DC_FlushRange(&ring[0][at], n * sizeof ring[0][0]);
        DC_FlushRange(&ring[1][at], n * sizeof ring[0][0]);
        rendered += n;
        stats.frames += n;
    }
}

void music_stop(void)
{
    if (!playing)
        return;
    sfx_route(NULL);
    soundStop(BOTH);
    playing = false;
    snd_stage_free(&stage);
}

bool music_play(const char *stem)
{
    static bool ready;
    if (!ready) {
        soundInit();
        soundPowerOn();
        ready = true;
    }
    music_stop();
    if (!snd_stage_load(&stage, stem, 0) || !snd_stage_start_fast(&stage, &fast, MUSIC_RATE)) {
        plat_log("Music: can't play %s\n", stem);
        snd_stage_free(&stage);
        return false;
    }
    memset(&stats, 0, sizeof stats);
    memset(longest, 0, sizeof longest);
    rendered = last_played = 0;
    render(AHEAD_MAX);
    for (unsigned side = 0; side < 2; side++)
        soundPreparePcm(CHANNEL + side, 2047, side ? 127 : 0, MUSIC_TIMER, SoundMode_Repeat, SoundFmt_Pcm16, ring[side], 0,
                        sizeof ring[0] / 4);
    soundStart(BOTH);
    started = tickGetCount();
    playing = true;
    sfx_route(&effects);
    return true;
}

void music_frame(void)
{
    if (!playing)
        return;
    uint64_t t0 = plat_time_us();
    u32 played = (u32)((tickGetCount() - started) / TICKS);
    stats.frames = 0;
    if ((s32)(played - rendered) > 0) {
        /* the channels have run into what they played half a second ago: go on from where they are */
        u32 skipped = played - rendered;
        stats.skips++;
        while (skipped) {
            static int16_t lost[CHUNK * 2];
            u32 n = skipped < CHUNK ? skipped : CHUNK;
            snd_fast_render(&fast, lost, n);
            skipped -= n;
        }
        rendered = played;
    }
    stats.ahead = ahead(played);
    render(played + stats.ahead);
    stats.render_us = (unsigned)(plat_time_us() - t0);
}

void music_get_stats(struct music_stats *st)
{
    *st = stats;
}

bool music_sounding(void)
{
    return playing && (soundGetActiveChannels() & BOTH) == BOTH;
}
