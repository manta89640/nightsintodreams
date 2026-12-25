/* The port's own save: the save slot's record and the best scores, as one block of
 * bytes with a checksum. Its entries are laid out as in the Saturn's save. */
#ifndef PORT_COMMON_SAVE_H
#define PORT_COMMON_SAVE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "scores.h"
#include "select.h"

enum { SAVE_BYTES = 12 + 12 + 4 * SELECT_PLACES + 24 * SCORE_DREAMS * SCORE_PLACES };

void save_pack(uint8_t out[SAVE_BYTES], const struct select_record *record, const struct score_table *scores);
/* False, and nothing changed, if it isn't a whole save of this version. */
bool save_unpack(const uint8_t *in, size_t size, struct select_record *record, struct score_table *scores);

#endif
