/* A stage's music on the DS: the fast renderer (port/common/snd_fast.h)
 * streamed through two of the console's sound channels, its ordinary voices
 * played by the other 14 (port/common/snd_hw.h). */
#ifndef PORT_DSI_MUSIC_H
#define PORT_DSI_MUSIC_H

#include <stdbool.h>

#include "common/snd_hw.h"

/* The rate the music is rendered and played at, as the channels' period on the
 * DS's sound clock: a multiple of 32. 512 is the mixer's own rate, 32728 Hz, at
 * which a channel is played sample for sample. 768, 21818 Hz, takes about a
 * fifth less of the ARM9 (docs/sound.md) and loses what lies above 11 kHz. */
#define MUSIC_TIMER 512
#define MUSIC_RATE  (16756991 / MUSIC_TIMER)

/* Starts a stage's music, in place of what was playing. stem: FORE, ALPS, MAG,
 * SEA, RUBB or SNOW. False (and silence) if its files are missing. */
bool music_play(const char *stem);
void music_stop(void);

/* Once a frame: renders what the channels will play before the next one comes,
 * and a frame or more beyond. A frame that takes longer than the music is
 * rendered ahead (twice the longest of the last four frames, from a thirtieth
 * to an eighth of a second) is heard as a skip: stop the music before loading a
 * stage. While it plays, the game's sound effects (port/common/sfx.h) join it,
 * heard that far ahead of now. */
void music_frame(void);

struct music_stats {
    unsigned render_us;     /* the last music_frame */
    unsigned frames;        /* audio frames it rendered */
    unsigned skips;         /* times the channels caught up with the rendering */
    unsigned ahead;         /* frames it now keeps rendered ahead: how late an effect is heard */
    unsigned events_us;     /* time the voices' events have taken since the song started */
    unsigned events;        /* and how many */
    struct snd_hw_stats voices;
};
void music_get_stats(struct music_stats *st);

/* Whether both channels are playing, asked of the ARM7. */
bool music_sounding(void);

#endif
