#ifndef CARTOS_MP3_GEN_H
#define CARTOS_MP3_GEN_H

/* Makes MP3 files for the tests, so that none has to be kept: a steady tone in
 * the frames that are to be loud, silence in the others. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { GEN_NO_INDEX = 0, GEN_XING, GEN_XING_BARE, GEN_VBRI } gen_index_t;

typedef struct {
    uint32_t    rate;       /* any of the nine, which sets the MPEG version */
    uint32_t    channels;
    uint32_t    frames;
    uint32_t    loud_from, loud_to; /* frames, [from, to) */
    uint32_t    kbps;       /* one the version has */
    uint32_t    kbps_loud;  /* for loud frames, 0 = the same */
    gen_index_t index;      /* XING_BARE has neither a count nor a table */
    bool        reservoir;  /* each frame's data lies in the frame before */
    bool        crc;        /* room for a checksum, not a correct one */
    uint32_t    id3v2;      /* bytes of tag content in front, 0 = no tag */
    bool        id3v1, ape; /* behind */
} gen_mp3_t;

uint32_t gen_frame_samples(const gen_mp3_t *g);
/* Returns the size, never more than cap: asserts that it fits. */
size_t   gen_mp3(const gen_mp3_t *g, uint8_t *out, size_t cap);

#endif
