#ifndef CARTOS_RDR_EPUB_H
#define CARTOS_RDR_EPUB_H

/* EPUB as a source of chapters for ibreader. Opening reads the directory of
 * the archive, the package file and the contents. A chapter is converted when
 * it is asked for, by reading its file once from front to back; pictures stay
 * in the archive until a page shows them. Long files become several chapters,
 * so that one chapter always fits.
 *
 *   rdr_zip.c   entries and their streams
 *   rdr_xml.c   tags and text out of a stream
 *   rdr_css.c   the few rules of style sheets that matter here
 *   rdr_html.c  one file to one chapter in memory
 *   rdr_epub.c  package, contents, chapters
 *   rdr_shelf.c what has been converted, on the card */
#include "reader/rd_session.h"

#include <stdatomic.h>

#define RDR_NONE     UINT32_MAX
#define RDR_PATH_MAX 512u

/* Zeroed room for n elements and one more, in steps. */
bool rdr_grow(const ikb_alloc_t *alloc, void **array, size_t size, uint32_t n, uint32_t *cap);

uint64_t rdr_hash(uint64_t h, const void *data, size_t n); /* FNV-1a; start with h = 0 */

/* ---- rdr_zip.c ---- */
typedef struct {
    uint64_t name; /* rdr_path_hash() */
    uint32_t at;   /* local header */
    uint32_t packed;
    uint32_t size;
    uint32_t crc;
    uint32_t listed; /* its place in the directory */
    uint16_t method;
    bool     locked; /* encrypted */
} rdr_entry_t;

typedef struct {
    const ikb_io_t *io;
    ikb_alloc_t     alloc;
    rdr_entry_t    *entry; /* by name */
    uint32_t        count;
} rdr_zip_t;

typedef struct rdr_stream rdr_stream_t;

ikb_err_t rdr_zip_open(rdr_zip_t *z, const ikb_io_t *io, const ikb_alloc_t *alloc);
void      rdr_zip_close(rdr_zip_t *z);
uint32_t  rdr_zip_find(const rdr_zip_t *z, uint64_t name); /* RDR_NONE */
/* The name as the archive has it, at most RDR_PATH_MAX - 1 bytes, terminated. */
ikb_err_t rdr_zip_name(const rdr_zip_t *z, uint32_t entry, char out[RDR_PATH_MAX]);

ikb_err_t rdr_stream_open(const rdr_zip_t *z, uint32_t entry, rdr_stream_t **out);
/* Fewer than n bytes only at the end. */
ikb_err_t rdr_stream_read(rdr_stream_t *s, void *buf, size_t n, size_t *out_n);
void      rdr_stream_close(rdr_stream_t *s);

/* Hash of where href leads from a file, upper and lower case alike; 0 when it
 * leaves the archive. *fragment gets the hash of what follows '#', or 0. */
uint64_t rdr_path_hash(const char *from, const char *href, uint32_t *fragment);

/* ---- rdr_xml.c ---- */
typedef enum { RDR_TOK_END, RDR_TOK_TEXT, RDR_TOK_OPEN, RDR_TOK_CLOSE } rdr_tok_t;

#define RDR_XML_BUF 8192u

typedef struct {
    rdr_stream_t *in;
    ikb_err_t     err;    /* set once: the stream broke, not the markup */
    bool          eof, cdata, cut; /* cut: the rest of a long tag is skipped */
    size_t        at, end;
    uint32_t      base;   /* of buf in the file */
    /* The token; valid until the next one. */
    uint32_t      offset; /* in the file */
    const char   *text;   /* TEXT */
    size_t        len;
    bool          raw;    /* entities stay as they are */
    bool          empty;  /* <tag/> */
    char          name[24]; /* lower case, without prefix */
    const char   *attrs;
    size_t        attrs_len;
    char          buf[RDR_XML_BUF];
} rdr_xml_t;

/* x is in memory of the caller's, which need not be cleared. */
ikb_err_t rdr_xml_open(rdr_xml_t *x, const rdr_zip_t *z, uint32_t entry);
void      rdr_xml_close(rdr_xml_t *x);
rdr_tok_t rdr_xml_next(rdr_xml_t *x);
/* Skips to the end of <script> and the like, of which the start was just read. */
void      rdr_xml_skip_raw(rdr_xml_t *x);
/* Value of an attribute with entities replaced, cut to fit. The name may be
 * "epub:type" or, for any prefix or none, "type". */
bool      rdr_xml_attr(const rdr_xml_t *x, const char *name, char *out, size_t cap);
/* One character; *pos moves on by at least one byte. 0 for what is none. */
uint32_t  rdr_xml_char(const char *s, size_t len, size_t *pos, bool raw);
size_t    rdr_utf8_put(uint32_t cp, char out[4]);
bool      rdr_word_in(const char *list, const char *word); /* of a class or type attribute */

/* ---- rdr_css.c ---- */
enum {
    RDR_CSS_ALIGN = 1, RDR_CSS_BOLD = 2, RDR_CSS_ITALIC = 4, RDR_CSS_HIDDEN = 8, RDR_CSS_PLAIN_LIST = 16
};

typedef struct {
    uint8_t set; /* RDR_CSS_* that this says something about */
    uint8_t on;  /* and which of them it switches on */
    uint8_t align;
} rdr_look_t;

typedef struct {
    uint32_t   sheet; /* entry */
    uint32_t   tag;   /* hash, 0 = any */
    uint32_t   cls;   /* hash, 0 = none asked for */
    rdr_look_t look;
} rdr_rule_t;

typedef struct {
    rdr_rule_t *rule;
    uint32_t    count, cap;
} rdr_css_t;

ikb_err_t rdr_css_read(rdr_css_t *css, const rdr_zip_t *z, uint32_t entry);
void      rdr_css_inline(const char *style, size_t len, rdr_look_t *look); /* adds to look */
void      rdr_css_look(const rdr_css_t *css, const uint32_t *sheet, uint32_t sheets, const char *tag,
                       const char *classes, rdr_look_t *look);

/* ---- rdr_html.c ---- */
#define RDR_PART_BYTES (256u * 1024u) /* of a file to a chapter; the last takes up to half more */

/* An entry of the contents. Entries into a file name the first of its chapters. */
typedef struct {
    uint32_t chapter;
    uint32_t id;      /* hash of the fragment, 0 = none */
    uint32_t title;   /* in titles */
    uint16_t title_len;
    uint8_t  level;
} rdr_toc_t;

typedef struct {
    uint32_t chapter; /* RDR_NONE = not known yet */
    uint32_t offset;
} rdr_place_t;

typedef struct {
    const rdr_zip_t *zip;
    const rdr_css_t *css;
    uint32_t         entry;
    uint32_t         part, parts;
    uint32_t         uid;
    const rdr_toc_t *toc; /* places looked for on the way */
    rdr_place_t     *place;
    uint32_t         toc_count;
} rdr_html_cfg_t;

typedef struct rdr_chapter rdr_chapter_t;

/* The chapter reads as an .ikc, its text and every picture once from front to
 * back, in pieces of any size. */
ikb_err_t rdr_html_open(const rdr_html_cfg_t *cfg, rdr_chapter_t **out, ikc_reader_t *reader);
void      rdr_html_close(rdr_chapter_t *c);
/* How much can be read at once from here on, at most max; 0 at the end. */
uint32_t  rdr_html_piece(const rdr_chapter_t *c, uint32_t at, uint32_t max);
/* A picture by its first bytes: format, or IKB_PIX_NONE. buf holds at least 64 bytes. */
uint8_t   rdr_picture_size(rdr_stream_t *s, uint8_t *buf, size_t cap, uint32_t *w, uint32_t *h);

/* ---- rdr_epub.c ---- */
typedef struct {
    uint32_t    entry;
    uint16_t    part, parts;
    uint32_t    bytes;  /* of markup */
    atomic_uint length; /* of the text, + 1; 0 until first opened */
} rdr_spine_t;

typedef struct {
    ikb_alloc_t  alloc;
    rdr_zip_t    zip;
    rdr_css_t    css;
    rdr_spine_t *spine;
    uint64_t    *prefix; /* of markup bytes, chapters + 1 */
    rdr_toc_t   *toc;
    char        *titles;
    uint32_t     chapters, spine_cap;
    uint32_t     toc_count, toc_cap;
    uint32_t     titles_len, titles_cap;
    rdr_place_t *place;  /* worker only: of every entry of the contents */
    uint32_t     cover;  /* entry of the picture, or RDR_NONE */
    char         title[256], author[128], lang[16];
} rdr_epub_t;

bool      rdr_epub_is(const ikb_io_t *io);
/* io stays in use until close. Close after a failure too. */
ikb_err_t rdr_epub_open(rdr_epub_t *e, const ikb_io_t *io, const ikb_alloc_t *alloc, rd_source_t *out);
void      rdr_epub_close(rdr_epub_t *e);
/* A chapter straight from the archive, as rdr_html_open(). Places it finds are kept. */
ikb_err_t rdr_epub_chapter(rdr_epub_t *e, uint32_t chapter, rdr_chapter_t **out, ikc_reader_t *reader);

#endif /* CARTOS_RDR_EPUB_H */
