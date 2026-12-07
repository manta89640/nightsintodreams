/* A stage's music on the DS: the fast renderer (port/common/snd_fast.h)
 * streamed through two of the console's sound channels. */
#ifndef PORT_DSI_MUSIC_H
#define PORT_DSI_MUSIC_H

#include <stdbool.h>

/* The DS mixer's own rate: a channel at it is played sample for sample. */
#define MUSIC_RATE 32728

/* Starts a stage's music, in place of what was playing. stem: FORE, ALPS, MAG,
 * SEA, RUBB or SNOW. False (and silence) if its files are missing. */
bool music_play(const char *stem);
void music_stop(void);

/* Once a frame: renders what the channels will play before the next one comes.
 * A frame that takes longer than the music is rendered ahead (an eighth of a
 * second) is heard as a skip: stop the music before loading a stage. */
void music_frame(void);

struct music_stats {
    unsigned render_us;     /* the last music_frame */
    unsigned frames;        /* audio frames it rendered */
    unsigned skips;         /* times the channels caught up with the rendering */
};
void music_get_stats(struct music_stats *st);

/* Whether both channels are playing, asked of the ARM7. */
bool music_sounding(void);

#endif
