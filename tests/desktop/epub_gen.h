#ifndef CARTOS_EPUB_GEN_H
#define CARTOS_EPUB_GEN_H

/* Makes a small EPUB for the tests, so that none has to be kept. Chapters:
 *   0 a picture alone   1 text with every kind of markup that matters
 *   2 to 4 one long file in three parts, its ids "s0" to "s59" one to a section
 *   5 the notes of chapter 1, where the contents do not lead
 * Contents: "Cover", "First", below it "Second half" (into chapter 1), "Long",
 * "Section 50" (into the last part of the long file). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GEN_EPUB_MAX      (256u * 1024u)
#define GEN_EPUB_SECTIONS 60u

typedef struct {
    bool stored;    /* nothing is compressed */
    bool ncx;       /* contents the way EPUB 2 has them */
    bool locked;    /* entries are marked as encrypted */
    bool drm;       /* META-INF/encryption.xml covers the text */
    bool broken;    /* the last chapter is packed in a way nobody knows */
    bool short_file; /* without the long file: three chapters, no "Long" and "Section 50" */
} gen_epub_t;

/* Returns the size, at most GEN_EPUB_MAX: asserts that it fits. */
size_t gen_epub(const gen_epub_t *g, uint8_t *out);

/* JPEG of 48 x 40, grey, each column 5 brighter than the one before. */
extern const uint8_t gen_progressive_jpeg[];
extern const size_t  gen_progressive_jpeg_len;
size_t gen_jpeg(uint32_t w, uint32_t h, uint8_t *out, size_t cap); /* colours, 4:2:0, brighter to the right */

#endif
