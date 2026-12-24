#include <nds.h>
#include <string.h>

#include "common/sfx.h"
#include "common/snd_hw.h"
#include "common/snd_stage.h"
#include "music.h"
#include "platform/platform.h"

/* Two channels, hard left and hard right, loop over a buffer each. Nothing
 * tells the ARM9 where they are playing, but they run off the clock the system
 * tick does, a whole number of ticks to a frame, so it counts.
 * The renderer hands its ordinary voices to the other 14 channels (snd_hw.h):
 * what it renders is FM, the effect and what it can't hand on, at half level as
 * the voices are.
 * Two threads share the work. The renderer, below the main loop, keeps from
 * LOW to HIGH rendered ahead of the channels in the time the game leaves
 * idle, so a busy passage of the music doesn't take a game frame's time. The
 * player, above the main loop, a thousand times a second plays the voices'
 * events (through calico's sound driver on the ARM7) when the channels reach
 * their frames, and renders itself only if less than URGENT is left: then a
 * long frame of the main loop can't starve the channels. The renderer is
 * theirs alone, under a lock; the main loop only queues the game's effects.
 * An effect is heard LOW to HIGH after the game asks for it. */
#define RING        16384       /* frames in each channel's buffer: half a second at the mixer's rate */
#define LOW         (MUSIC_RATE * 40 / 1000)    /* frames ahead of the channels below which it renders */
#define HIGH        (MUSIC_RATE * 56 / 1000)    /* and how far ahead it renders then */
#define URGENT      (MUSIC_RATE * 12 / 1000)    /* below which the player renders, up to LOW */
#define CHUNK       512
#define TICKS       (MUSIC_TIMER * 2 / 64)      /* system ticks, of 64 system clocks, to a frame */
#define CHANNEL     4           /* and the next: plain PCM channels, not the capture or PSG ones */
#define BOTH        (3u << CHANNEL)
#define VOICES      (0xFFFFu & ~BOTH)
#define HALF        1024        /* the channels' volume of the renderer's output: half, as the voices */
#define PLAYER_HZ   1000        /* how often the thread looks */
#define COMMANDS    64          /* commands the main loop can have waiting for the thread */

_Static_assert(SOUND_CLOCK / MUSIC_TIMER == MUSIC_RATE && MUSIC_TIMER % 32 == 0 && TICK_FREQ == SYSTEM_CLOCK / 64,
               "the channels' rate");

static int16_t ring[2][RING] ALIGN(32);     /* the ARM7 reads these: whole cache lines */
static struct snd_stage stage;
static struct snd_fast fast;
static struct snd_hw hw;
static bool playing;
static u64 started;             /* the tick the channels started on */
static volatile u32 rendered;   /* frames since then */
static struct music_stats stats;

static Thread player, renderer;
static u8 player_stack[8192] ALIGN(8);
static u8 renderer_stack[8192] ALIGN(8);
static Mutex render_lock;
static volatile bool player_on;
static volatile u32 render_total_us, events_total_us, events_total, skips_total, frames_total;
static u32 render_seen, frames_seen;    /* the totals at the main loop's last look */

/* The game's effects, from the main loop to the thread: one writer, one reader. */
static struct snd_driver_command command[COMMANDS];
static volatile u32 command_head, command_tail;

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
        frames_total += n;
    }
}

static u32 playing_frame(void)
{
    return (u32)((tickGetCount() - started) / TICKS);
}

static u32 us_since(u32 t0)    /* not plat_time_us: its running total is the main thread's */
{
    return (u32)((u64)(cpuGetTiming() - t0) * 1000000 / BUS_CLOCK);
}

/* Under render_lock: the game's effects, then rendering up to `until`, a
 * chunk at a time with the lock let go between, so the player waits at most
 * a chunk for it. */
static void render_locked(u32 until)
{
    mutexLock(&render_lock);
    u32 t0 = cpuGetTiming(), played = playing_frame();
    if ((s32)(played - rendered) > 0) {
        /* the channels have run into what they played half a second ago: go on from where they are */
        u32 skipped = played - rendered;
        skips_total++;
        while (skipped) {
            static int16_t lost[CHUNK * 2];
            u32 n = skipped < CHUNK ? skipped : CHUNK;
            snd_fast_render(&fast, lost, n);
            skipped -= n;
        }
        rendered = played;
    }
    for (; command_tail != command_head; command_tail++) {
        __sync_synchronize();
        snd_effect_command(&fast.song, &command[command_tail % COMMANDS]);
    }
    render_total_us += us_since(t0);
    mutexUnlock(&render_lock);
    while ((s32)(until - rendered) > 0) {
        mutexLock(&render_lock);
        t0 = cpuGetTiming();
        u32 step = until - rendered;
        render(rendered + (step < CHUNK ? step : CHUNK));
        render_total_us += us_since(t0);
        mutexUnlock(&render_lock);
    }
}

static int renderer_main(void *arg)
{
    (void)arg;
    while (player_on) {
        if ((s32)(rendered - playing_frame()) < (s32)LOW)
            render_locked(playing_frame() + HIGH);
        else
            threadSleep(2000);
    }
    return 0;
}

static int player_main(void *arg)
{
    (void)arg;
    TickTask timer;
    threadTimerStart(&timer, PLAYER_HZ);
    while (player_on) {
        threadTimerWait(&timer);
        u32 played = playing_frame();
        if ((s32)(rendered - played) < (s32)URGENT)
            render_locked(played + LOW);
        u32 t0 = cpuGetTiming();
        played = playing_frame();
        struct snd_hw_event e;
        while (snd_hw_next(&hw, played, &e)) {
            play_event(&e);
            events_total++;
        }
        events_total_us += us_since(t0);
    }
    tickTaskStop(&timer);
    return 0;
}

static void queue_command(struct snd_driver_command c)
{
    u32 head = command_head;
    if (head - command_tail >= COMMANDS)
        return;                 /* the thread is that many behind: this one is lost */
    command[head % COMMANDS] = c;
    __sync_synchronize();
    command_head = head + 1;
}

static void effect_play(void *user, unsigned ctl, unsigned bank, unsigned song)
{
    (void)user;
    queue_command((struct snd_driver_command){ 1, { (uint8_t)ctl, (uint8_t)bank, (uint8_t)song } });
}

static void effect_stop(void *user, unsigned ctl)
{
    (void)user;
    queue_command((struct snd_driver_command){ 2, { (uint8_t)ctl } });
}

static void effect_transpose(void *user, unsigned ctl, unsigned semitones)
{
    (void)user;
    queue_command((struct snd_driver_command){ 0x17, { (uint8_t)ctl, (uint8_t)semitones } });
}

static void effect_pan(void *user, unsigned ctl, unsigned pan)
{
    (void)user;
    queue_command((struct snd_driver_command){ 0x0E, { (uint8_t)ctl, (uint8_t)pan } });
}

static void effect_volume(void *user, unsigned ctl, unsigned volume, unsigned rate)
{
    (void)user;
    queue_command((struct snd_driver_command){ 5, { (uint8_t)ctl, (uint8_t)volume, (uint8_t)rate } });
}

static void effect_level(void *user, unsigned ctl, int offset)
{
    (void)user;
    queue_command((struct snd_driver_command){ 0x18, { (uint8_t)ctl, (uint8_t)offset } });
}

static void effect_voice_pans(void *user, const unsigned char pans[4])
{
    (void)user;
    queue_command((struct snd_driver_command){ 0x11, { pans[0], pans[1], pans[2], pans[3] } });
}

static const struct sfx_sink effects = {
    effect_play, effect_stop, effect_transpose, effect_pan, effect_volume, effect_level, effect_voice_pans, NULL,
};

void music_stop(void)
{
    if (!playing)
        return;
    sfx_route(NULL);
    player_on = false;
    threadJoin(&player);
    threadJoin(&renderer);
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
    rendered = 0;
    render_total_us = events_total_us = events_total = skips_total = frames_total = 0;
    render_seen = frames_seen = 0;
    command_head = command_tail = 0;
    render(HIGH);
    for (unsigned side = 0; side < 2; side++)
        soundPreparePcm(CHANNEL + side, HALF, side ? 127 : 0, MUSIC_TIMER, SoundMode_Repeat, SoundFmt_Pcm16, ring[side], 0,
                        sizeof ring[0] / 4);
    soundStart(BOTH);
    started = tickGetCount();
    playing = true;
    player_on = true;
    threadPrepare(&player, player_main, NULL, &player_stack[sizeof player_stack], MAIN_THREAD_PRIO - 8);
    threadStart(&player);
    threadPrepare(&renderer, renderer_main, NULL, &renderer_stack[sizeof renderer_stack], MAIN_THREAD_PRIO + 4);
    threadStart(&renderer);
    sfx_route(&effects);
    return true;
}

void music_frame(void)
{
    if (!playing)
        return;
    u32 render_us = render_total_us, frames = frames_total;
    stats.render_us = render_us - render_seen;
    stats.frames = frames - frames_seen;
    render_seen = render_us;
    frames_seen = frames;
    stats.skips = skips_total;
    stats.ahead = rendered - playing_frame();
}

void music_get_stats(struct music_stats *st)
{
    *st = stats;
    st->render_total_us = render_total_us;
    st->events_us = events_total_us;
    st->events = events_total;
    st->voices = hw.stats;
}

bool music_sounding(void)
{
    return playing && (soundGetActiveChannels() & BOTH) == BOTH;
}
