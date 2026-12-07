#include <nds.h>
#include <string.h>

#include "common/sfx.h"
#include "common/snd_hw.h"
#include "common/snd_stage.h"
#include "music.h"
#include "platform/platform.h"

/* Two channels, hard left and hard right, loop over a buffer each. The ARM9
 * keeps rendering ahead of where they play. Nothing tells it where that is,
 * but they run off the clock the system tick does, a whole number of ticks to
 * a frame, so it counts.
 * The renderer hands its ordinary voices to the other 14 channels (snd_hw.h):
 * what it renders is FM, the effect and what it can't hand on, at half level as
 * the voices are. A thread plays the voices' events when the two channels'
 * playing reaches their time, a thousand times a second, through calico's sound
 * driver on the ARM7.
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
#define VOICES      (0xFFFFu & ~BOTH)
#define HALF        1024        /* the channels' volume of the renderer's output: half, as the voices */
#define EVENTS_HZ   1000        /* how often the voices' events are looked at */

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
static struct snd_hw hw;
static Thread player;
static u8 player_stack[1024] ALIGN(8);
static volatile bool player_on;
static volatile u32 player_us, player_events;

static const uint8_t voice_channels[] = { 0, 1, 2, 3, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
_Static_assert(CHANNEL == 4, "the voices' channels are the others");

static void play_event(const struct snd_hw_event *e)
{
    switch (e->op) {
    case SND_HW_START: {
        const struct snd_hw_sample *s = e->sample;
        soundPreparePcm(e->ch | SOUND_START, e->volume, e->pan, e->timer,
                        s->loop ? SoundMode_Repeat : SoundMode_OneShot, s->pcm16 ? SoundFmt_Pcm16 : SoundFmt_Pcm8,
                        s->data, s->loop ? s->loop_words : 0, s->loop ? s->words - s->loop_words : s->words);
        break;
    }
    case SND_HW_LEVEL:
        soundChSetVolume(e->ch, e->volume);
        soundChSetPan(e->ch, e->pan);
        break;
    case SND_HW_RATE:
        soundChSetTimer(e->ch, e->timer);
        break;
    default:
        soundStop(1u << e->ch);
        break;
    }
}

/* The voices' events, each as the channels' playing reaches its frame. */
static int play_events(void *arg)
{
    (void)arg;
    TickTask timer;
    threadTimerStart(&timer, EVENTS_HZ);
    while (player_on) {
        threadTimerWait(&timer);
        u32 t0 = cpuGetTiming();        /* not plat_time_us: its running total is the main thread's */
        u32 now = (u32)((tickGetCount() - started) / TICKS);
        struct snd_hw_event e;
        while (snd_hw_next(&hw, now, &e)) {
            play_event(&e);
            player_events++;
        }
        player_us += (u32)((u64)(cpuGetTiming() - t0) * 1000000 / BUS_CLOCK);
    }
    tickTaskStop(&timer);
    return 0;
}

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
    player_on = false;
    threadJoin(&player);
    soundStop(BOTH | VOICES);
    playing = false;
    snd_hw_free(&hw);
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
    if (!snd_stage_load(&stage, stem, 0) || !snd_stage_start_fast(&stage, &fast, MUSIC_RATE) ||
        !snd_hw_init(&hw, &stage.banks, stage.words, voice_channels, sizeof voice_channels)) {
        plat_log("Music: can't play %s\n", stem);
        snd_hw_free(&hw);
        snd_stage_free(&stage);
        return false;
    }
    DC_FlushAll();              /* the samples, for the ARM7 */
    hw.sends = true;
    fast.hw = &hw;
    fast.fm_half = true;
    snd_fast_effect_half(&fast);
    memset(&stats, 0, sizeof stats);
    memset(longest, 0, sizeof longest);
    rendered = last_played = 0;
    render(AHEAD_MAX);
    for (unsigned side = 0; side < 2; side++)
        soundPreparePcm(CHANNEL + side, HALF, side ? 127 : 0, MUSIC_TIMER, SoundMode_Repeat, SoundFmt_Pcm16, ring[side], 0,
                        sizeof ring[0] / 4);
    soundStart(BOTH);
    started = tickGetCount();
    playing = true;
    player_on = true;
    player_us = player_events = 0;
    threadPrepare(&player, play_events, NULL, &player_stack[sizeof player_stack], MAIN_THREAD_PRIO - 8);
    threadStart(&player);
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
    st->events_us = player_us;
    st->events = player_events;
    st->voices = hw.stats;
}

bool music_sounding(void)
{
    return playing && (soundGetActiveChannels() & BOTH) == BOTH;
}
