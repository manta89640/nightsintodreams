#include "snd_hw.h"

#include <stdlib.h>
#include <string.h>

#include "be.h"

/* A slot's sample as the key of the table: its start address and format, its loop. */
static void key_of(uint32_t sa, bool pcm8, bool loop, unsigned lsa, unsigned lea, uint32_t key[2])
{
    key[0] = (sa & 0xFFFFF) | (pcm8 ? 1u << 20 : 0) | (loop ? 1u << 21 : 0);
    key[1] = lsa | (uint32_t)lea << 16;
}

static unsigned hash(const uint32_t key[2])
{
    return (key[0] * 2654435761u ^ key[1] * 40503u) % SND_HW_SAMPLES;
}

static struct snd_hw_sample *lookup(const struct snd_hw *hw, const uint32_t key[2])
{
    for (unsigned i = hash(key), n = 0; n < SND_HW_SAMPLES; i = (i + 1) % SND_HW_SAMPLES, n++) {
        const struct snd_hw_sample *e = &hw->sample[i];
        if (!e->data)
            return (struct snd_hw_sample *)e;
        if (e->key[0] == key[0] && e->key[1] == key[1])
            return (struct snd_hw_sample *)e;
    }
    return NULL;
}

/* Sample i of the layer's sample, 0 past the file. */
static int sample_at(const struct snd_banks *b, const int16_t *words, uint32_t sa, bool pcm8, uint32_t i)
{
    if (pcm8) {
        uint32_t off = ((sa + i) & 0xFFFFF) - SND_RAM_SND;
        return off < b->snd_size ? (int8_t)b->snd[off] : 0;
    }
    uint32_t off = ((((sa >> 1) + i) & 0x7FFFF) << 1) - SND_RAM_SND;
    return off + 1 < b->snd_size ? words[off / 2] : 0;
}

/* Converts a layer's sample: silence before it so that its loop starts on a
 * word, and its loop repeated until it is a whole number of words long. */
static bool convert(struct snd_hw *hw, const struct snd_banks *b, const int16_t *words, uint32_t sa, bool pcm8,
                    bool loop, unsigned lsa, unsigned lea)
{
    uint32_t key[2];
    key_of(sa, pcm8, loop, lsa, lea, key);
    struct snd_hw_sample *e = lookup(hw, key);
    if (!e || e->data)
        return e != NULL;
    if (!lea || lsa > lea || ((sa & 0xFFFFF) - SND_RAM_SND) >= b->snd_size)
        return true;            /* nothing a channel can play; the renderer keeps it */
    unsigned per = pcm8 ? 4 : 2;            /* samples a word */
    unsigned pad = loop ? (per - lsa % per) % per : 0, len = lea - lsa, times = 1;
    if (loop)
        while (len * times % per)
            times++;
    uint32_t total = pad + (loop ? lsa + len * times : lea);
    total = (total + per - 1) / per * per;
    size_t bytes = total * (pcm8 ? 1u : 2u);
    void *data = malloc(bytes);
    if (!data)
        return false;
    memset(data, 0, bytes);
    for (uint32_t i = 0, end = loop ? lsa + len * times : lea; i < end; i++) {
        uint32_t from = i < lea ? i : lsa + (i - lsa) % len;
        int v = sample_at(b, words, sa, pcm8, from);
        if (pcm8)
            ((int8_t *)data)[pad + i] = (int8_t)v;
        else
            ((int16_t *)data)[pad + i] = (int16_t)v;
    }
    e->key[0] = key[0];
    e->key[1] = key[1];
    e->data = data;
    e->pad = (uint16_t)pad;
    e->pcm16 = !pcm8;
    e->loop = loop;
    e->loop_words = (pad + lsa) / per;
    e->words = total / per;
    hw->samples++;
    hw->sample_bytes += bytes;
    return true;
}

bool snd_hw_init(struct snd_hw *hw, const struct snd_banks *banks, const int16_t *words, const uint8_t *numbers,
                 unsigned channels)
{
    memset(hw, 0, sizeof *hw);
    hw->channels = channels < SND_HW_CHANNELS ? channels : SND_HW_CHANNELS;
    memcpy(hw->channel, numbers, hw->channels);
    memset(hw->slot_channel, -1, sizeof hw->slot_channel);
    memset(hw->channel_slot, -1, sizeof hw->channel_slot);
    for (unsigned id = 0; id < SND_BANKS; id++) {
        uint32_t at = banks->bank[id];
        if (!at || at - SND_RAM_SND + 10 > banks->snd_size)
            continue;
        const uint8_t *bank = banks->snd + (at - SND_RAM_SND);
        size_t room = banks->snd_size - (at - SND_RAM_SND);
        unsigned voices = be16(bank) < 8 ? 0 : (be16(bank) - 8u) / 2;
        for (unsigned v = 0; v < voices && 8 + v * 2 + 2 <= room; v++) {
            unsigned vo = be16(bank + 8 + v * 2);
            if (vo + 4u > room)
                continue;
            unsigned layers = (bank[vo + 2] & 0x7F) + 1u;
            for (unsigned k = 0; k < layers && vo + 4u + (k + 1) * 32u <= room; k++) {
                const uint8_t *l = bank + vo + 4 + k * 32;
                uint32_t start = be32(l + 2) + at;
                unsigned flags = start >> 16 & 0xFFF;
                if (!convert(hw, banks, words, start & 0xFFFFF, flags & 0x10, (flags >> 5 & 3) != 0, be16(l + 6),
                             be16(l + 8)))
                    return false;
            }
        }
    }
    return true;
}

void snd_hw_free(struct snd_hw *hw)
{
    for (unsigned i = 0; i < SND_HW_SAMPLES; i++)
        free(hw->sample[i].data);
    memset(hw, 0, sizeof *hw);
}

const struct snd_hw_sample *snd_hw_find(const struct snd_hw *hw, const struct snd_slot *t)
{
    uint32_t key[2];
    key_of(t->sa, t->pcm8, t->loop != 0, t->lsa, t->lea, key);
    const struct snd_hw_sample *e = lookup(hw, key);
    return e && e->data ? e : NULL;
}

void snd_hw_put(struct snd_hw *hw, const struct snd_hw_event *e)
{
    uint32_t head = hw->head;
    if (head - hw->tail >= SND_HW_EVENTS) {
        hw->stats.lost++;
        return;
    }
    hw->event[head % SND_HW_EVENTS] = *e;
    __sync_synchronize();       /* the event before the head that shows it: the reader may be another thread */
    hw->head = head + 1;
    hw->stats.events++;
}

bool snd_hw_next(struct snd_hw *hw, uint32_t frame, struct snd_hw_event *e)
{
    uint32_t tail = hw->tail;
    if (tail == hw->head)
        return false;
    const struct snd_hw_event *next = &hw->event[tail % SND_HW_EVENTS];
    if (frame != UINT32_MAX && (int32_t)(next->frame - frame) > 0)
        return false;
    *e = *next;
    __sync_synchronize();
    hw->tail = tail + 1;
    return true;
}
