/*
 * The game's sound effects, asked for where the game asks for them. The game
 * calls snd_seq_start (0x0600E4C4), snd_seq_stop (0x0600E4F6), snd_seq_transpose
 * (0x0600E844) and snd_seq_pan (0x0600E868), which queue driver commands 1, 2,
 * 0x17 and 0x0E for the 68000 (docs/sound.md); these take the same arguments. The
 * platform plays them, with the music: on the DSi, port/dsi/music.c hands them to
 * the fast renderer (snd_effect_start).
 */
#ifndef PORT_COMMON_SFX_H
#define PORT_COMMON_SFX_H

/* ctl: the sequence control number, 1-7 (the game keeps 0 for the music). bank
 * and song: the sequence, in the stage's *SND file; banks 1-3 are the effects.
 * Starting a number that is playing stops what it played. */
void sfx_play(unsigned ctl, unsigned bank, unsigned song);
void sfx_stop(unsigned ctl);

/* Semitones added to the notes ctl starts from here on. */
void sfx_transpose(unsigned ctl, unsigned semitones);

/* snd_seq_pan always sets bit 7 of the pan, which to the driver means "forget the
 * pans this number has": whatever the game passes, the sound plays where it was
 * written to. */
void sfx_pan(unsigned ctl, unsigned pan);

/* Where they go: the platform's player, or nowhere (NULL, as at the start). */
struct sfx_sink {
    void (*play)(void *user, unsigned ctl, unsigned bank, unsigned song);
    void (*stop)(void *user, unsigned ctl);
    void (*transpose)(void *user, unsigned ctl, unsigned semitones);
    void (*pan)(void *user, unsigned ctl, unsigned pan);
    void *user;
};
void sfx_route(const struct sfx_sink *sink);

#endif
