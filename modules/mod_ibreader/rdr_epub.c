#include "rdr_epub.h"

#include <string.h>

#define MAX_CHAPTERS 20000u
#define MAX_TOC      20000u
#define MAX_SHEETS   64u
#define TITLE_BYTES  255u

typedef struct {
    uint32_t id;
    uint32_t entry;
    uint8_t  what;
} item_t;
enum { ITEM_PAGE = 1, ITEM_NAV = 2, ITEM_NCX = 4, ITEM_SHEET = 8, ITEM_IMAGE = 16 };

/* While the package is read. */
typedef struct {
    rdr_epub_t *e;
    item_t     *item;
    uint32_t    items, items_cap;
    uint32_t    nav, ncx; /* entries */
    uint32_t    cover;    /* hash of the id EPUB 2 names it by, 0 = none */
    char        path[RDR_PATH_MAX];
    char        value[RDR_PATH_MAX];
    char        title[TITLE_BYTES + 1u];
    size_t      title_len;
    rdr_xml_t   xml;
} package_t;

static uint32_t id_hash(const char *s) { return (uint32_t)rdr_hash(0u, s, strlen(s)); }

/* ---- Chapters ---- */

static ikb_err_t add_chapters(rdr_epub_t *e, uint32_t entry)
{
    for (uint32_t i = e->chapters; i > 0u; --i) {
        if (e->spine[i - 1u].entry == entry) return IKB_OK; /* named twice */
    }
    const uint32_t size = e->zip.entry[entry].size;
    uint32_t parts = size / RDR_PART_BYTES + (size % RDR_PART_BYTES > RDR_PART_BYTES / 2u ? 1u : 0u);
    if (parts == 0u) parts = 1u;
    if (parts > MAX_CHAPTERS - e->chapters) return IKB_ERR_LIMIT;
    for (uint32_t i = 0u; i < parts; ++i) {
        if (!rdr_grow(&e->alloc, (void **)&e->spine, sizeof(*e->spine), e->chapters, &e->spine_cap)) return IKB_ERR_NOMEM;
        rdr_spine_t *s = &e->spine[e->chapters++];
        s->entry = entry;
        s->part = (uint16_t)i;
        s->parts = (uint16_t)parts;
        s->bytes = i + 1u < parts ? RDR_PART_BYTES : size - i * RDR_PART_BYTES;
        atomic_init(&s->length, 0u);
    }
    return IKB_OK;
}

static rdr_html_cfg_t html_cfg(const rdr_epub_t *e, uint32_t chapter)
{
    const rdr_spine_t *s = &e->spine[chapter];
    return (rdr_html_cfg_t){
        .zip = &e->zip, .css = &e->css, .entry = s->entry, .part = s->part, .parts = s->parts, .uid = chapter,
        .toc = e->toc, .place = e->place, .toc_count = e->toc_count
    };
}

static uint32_t chapter_count(void *ctx) { return ((const rdr_epub_t *)ctx)->chapters; }

static ikb_err_t chapter_meta(void *ctx, uint32_t index, rd_chapter_meta_t *out)
{
    const rdr_epub_t *e = (const rdr_epub_t *)ctx;
    if (index >= e->chapters) return IKB_ERR_NOT_FOUND;
    *out = (rd_chapter_meta_t){.chapter_uid = index, .text_raw_size = e->spine[index].bytes};
    return IKB_OK;
}

ikb_err_t rdr_epub_chapter(rdr_epub_t *e, uint32_t chapter, rdr_chapter_t **out, ikc_reader_t *reader)
{
    if (chapter >= e->chapters) return IKB_ERR_NOT_FOUND;
    const rdr_html_cfg_t cfg = html_cfg(e, chapter);
    const ikb_err_t err = rdr_html_open(&cfg, out, reader);
    if (err == IKB_OK) {
        atomic_store_explicit(&e->spine[chapter].length, reader->hdr.text_raw_size + 1u, memory_order_relaxed);
    }
    return err;
}

static ikb_err_t open_chapter(void *ctx, uint32_t index, ikc_reader_t *out)
{
    rdr_chapter_t *c = NULL;
    return rdr_epub_chapter((rdr_epub_t *)ctx, index, &c, out);
}

static void close_chapter(void *ctx, uint32_t index, ikc_reader_t *ch)
{
    (void)ctx;
    (void)index;
    rdr_html_close((rdr_chapter_t *)ch->io.ctx);
}

/* ---- Contents ---- */

static ikb_err_t add_toc(package_t *p, const char *href, uint32_t level)
{
    rdr_epub_t *e = p->e;
    while (p->title_len > 0u && p->title[p->title_len - 1u] == ' ') --p->title_len;
    if (p->title_len == 0u || e->toc_count == MAX_TOC) return IKB_OK;
    uint32_t id = 0u, chapter = 0u;
    const uint32_t entry = rdr_zip_find(&e->zip, rdr_path_hash(p->path, href, &id));
    /* Contents follow the book, so the search starts where the last one ended. */
    const uint32_t from = e->toc_count != 0u ? e->toc[e->toc_count - 1u].chapter : 0u;
    while (chapter < e->chapters && e->spine[(from + chapter) % e->chapters].entry != entry) ++chapter;
    if (chapter == e->chapters) return IKB_OK;
    chapter = (from + chapter) % e->chapters;
    chapter -= e->spine[chapter].part;
    if (!rdr_grow(&e->alloc, (void **)&e->toc, sizeof(*e->toc), e->toc_count, &e->toc_cap)) return IKB_ERR_NOMEM;
    while (e->titles_len + p->title_len >= e->titles_cap) {
        if (!rdr_grow(&e->alloc, (void **)&e->titles, 1u, e->titles_cap, &e->titles_cap)) return IKB_ERR_NOMEM;
    }
    memcpy(e->titles + e->titles_len, p->title, p->title_len);
    e->toc[e->toc_count++] = (rdr_toc_t){
        .chapter = chapter, .id = id, .title = e->titles_len, .title_len = (uint16_t)p->title_len,
        .level = (uint8_t)(level < 8u ? level : 8u)
    };
    e->titles_len += (uint32_t)p->title_len;
    return IKB_OK;
}

static void add_title(package_t *p)
{
    const rdr_xml_t *x = &p->xml;
    for (size_t i = 0u; i < x->len;) {
        uint32_t cp = rdr_xml_char(x->text, x->len, &i, x->raw);
        if (cp < 0x20u || cp == 0xA0u || cp == 0x2028u || cp == 0x3000u) cp = ' ';
        if (cp == 0x7Fu || (cp >= 0x80u && cp <= 0x9Fu) || cp == 0xFEFFu || cp == 0x200Bu) continue;
        if (cp == ' ' && (p->title_len == 0u || p->title[p->title_len - 1u] == ' ')) continue;
        char utf8[4];
        const size_t n = rdr_utf8_put(cp, utf8);
        if (p->title_len + n > TITLE_BYTES) return;
        memcpy(p->title + p->title_len, utf8, n);
        p->title_len += n;
    }
}

static ikb_err_t open_part(package_t *p, uint32_t entry)
{
    const ikb_err_t err = rdr_zip_name(&p->e->zip, entry, p->path);
    return err == IKB_OK ? rdr_xml_open(&p->xml, &p->e->zip, entry) : err;
}

static ikb_err_t close_part(package_t *p, ikb_err_t err)
{
    if (err == IKB_OK) err = p->xml.err;
    rdr_xml_close(&p->xml);
    return err;
}

/* <navPoint><navLabel><text>title</text></navLabel><content src=""/> children </navPoint> */
static ikb_err_t read_ncx(package_t *p)
{
    rdr_xml_t *x = &p->xml;
    ikb_err_t err = open_part(p, p->ncx);
    uint32_t depth = 0u;
    bool text = false;
    rdr_tok_t t;
    while (err == IKB_OK && (t = rdr_xml_next(x)) != RDR_TOK_END) {
        if (t == RDR_TOK_TEXT) {
            if (text) add_title(p);
        } else if (strcmp(x->name, "navpoint") == 0) {
            if (t == RDR_TOK_OPEN) ++depth;
            else if (depth != 0u) --depth;
            p->title_len = 0u;
        } else if (strcmp(x->name, "text") == 0) {
            text = t == RDR_TOK_OPEN && depth != 0u && !x->empty;
        } else if (depth != 0u && t == RDR_TOK_OPEN && strcmp(x->name, "content") == 0 &&
                   rdr_xml_attr(x, "src", p->value, sizeof(p->value))) {
            err = add_toc(p, p->value, depth - 1u);
        }
    }
    return close_part(p, err);
}

/* <nav epub:type="toc"><ol><li><a href="">title</a> <ol> children </ol></li></ol></nav> */
static ikb_err_t read_nav(package_t *p)
{
    rdr_xml_t *x = &p->xml;
    ikb_err_t err = open_part(p, p->nav);
    uint32_t depth = 0u;
    bool in = false, link = false;
    rdr_tok_t t;
    while (err == IKB_OK && (t = rdr_xml_next(x)) != RDR_TOK_END) {
        if (t == RDR_TOK_TEXT) {
            if (link) add_title(p);
        } else if (strcmp(x->name, "nav") == 0) {
            if (t == RDR_TOK_CLOSE && in) break;
            in = t == RDR_TOK_OPEN && rdr_xml_attr(x, "epub:type", p->value, sizeof(p->value)) &&
                 rdr_word_in(p->value, "toc");
        } else if (in && strcmp(x->name, "ol") == 0) {
            if (t == RDR_TOK_OPEN) ++depth;
            else if (depth != 0u) --depth;
        } else if (in && strcmp(x->name, "a") == 0) {
            if (link) err = add_toc(p, p->value, depth != 0u ? depth - 1u : 0u);
            link = t == RDR_TOK_OPEN && rdr_xml_attr(x, "href", p->value, sizeof(p->value));
            p->title_len = 0u;
        }
    }
    return close_part(p, err);
}

/* ---- Package ---- */

static ikb_err_t add_item(package_t *p)
{
    rdr_epub_t *e = p->e;
    const rdr_xml_t *x = &p->xml;
    item_t it = {0};
    if (!rdr_xml_attr(x, "id", p->value, sizeof(p->value))) return IKB_OK;
    it.id = id_hash(p->value);
    if (!rdr_xml_attr(x, "href", p->value, sizeof(p->value))) return IKB_OK;
    it.entry = rdr_zip_find(&e->zip, rdr_path_hash(p->path, p->value, NULL));
    if (it.entry == RDR_NONE) return IKB_OK;
    (void)rdr_xml_attr(x, "media-type", p->value, sizeof(p->value));
    if (strstr(p->value, "html") || strstr(p->value, "oeb1-document")) it.what |= ITEM_PAGE;
    if (strstr(p->value, "ncx")) it.what |= ITEM_NCX;
    if (strstr(p->value, "css")) it.what |= ITEM_SHEET;
    if (strncmp(p->value, "image/", 6u) == 0) it.what |= ITEM_IMAGE;
    (void)rdr_xml_attr(x, "properties", p->value, sizeof(p->value));
    if (rdr_word_in(p->value, "cover-image")) e->cover = it.entry;
    if (rdr_word_in(p->value, "nav")) it.what |= ITEM_NAV;
    if ((it.what & ITEM_NAV) != 0u) p->nav = it.entry;
    if ((it.what & ITEM_NCX) != 0u) p->ncx = it.entry;
    if (it.what == 0u) return IKB_OK;
    if (!rdr_grow(&e->alloc, (void **)&p->item, sizeof(it), p->items, &p->items_cap)) return IKB_ERR_NOMEM;
    p->item[p->items++] = it;
    return IKB_OK;
}

static ikb_err_t add_page(package_t *p, uint32_t *next)
{
    if (!rdr_xml_attr(&p->xml, "idref", p->value, sizeof(p->value))) return IKB_OK;
    const uint32_t id = id_hash(p->value);
    for (uint32_t k = 0u; k < p->items; ++k) { /* usually in the same order */
        const uint32_t i = (*next + k) % p->items;
        if (p->item[i].id != id) continue;
        *next = i + 1u;
        /* The contents as a page: its links would lead nowhere. */
        if ((p->item[i].what & ITEM_PAGE) == 0u || (p->item[i].what & ITEM_NAV) != 0u) return IKB_OK;
        return add_chapters(p->e, p->item[i].entry);
    }
    return IKB_OK;
}

/* The first one counts. Its text has been collected like a title of the contents. */
static void keep_name(package_t *p, char *out, size_t cap)
{
    size_t n = p->title_len;
    while (n > 0u && p->title[n - 1u] == ' ') --n;
    if (out[0] != '\0' || n == 0u) return;
    if (n >= cap) n = cap - 1u;
    while (n > 0u && ((uint8_t)p->title[n] & 0xC0u) == 0x80u && n < p->title_len) --n; /* whole characters */
    memcpy(out, p->title, n);
    out[n] = '\0';
}

static void read_name(package_t *p, rdr_tok_t t)
{
    rdr_epub_t *e = p->e;
    const char *n = p->xml.name;
    if (t == RDR_TOK_TEXT) add_title(p);
    else if (t == RDR_TOK_OPEN) p->title_len = 0u;
    else if (strcmp(n, "title") == 0) keep_name(p, e->title, sizeof(e->title));
    else if (strcmp(n, "creator") == 0) keep_name(p, e->author, sizeof(e->author));
    else if (strcmp(n, "language") == 0) keep_name(p, e->lang, sizeof(e->lang));
    if (t == RDR_TOK_OPEN && strcmp(n, "meta") == 0 && rdr_xml_attr(&p->xml, "name", p->value, sizeof(p->value)) &&
        strcmp(p->value, "cover") == 0 && rdr_xml_attr(&p->xml, "content", p->value, sizeof(p->value))) {
        p->cover = id_hash(p->value);
    }
}

static ikb_err_t read_package(package_t *p, uint32_t entry)
{
    rdr_xml_t *x = &p->xml;
    ikb_err_t err = open_part(p, entry);
    uint32_t next = 0u;
    bool names = true; /* the metadata, which come first */
    while (err == IKB_OK) {
        const rdr_tok_t t = rdr_xml_next(x);
        if (t == RDR_TOK_END) break;
        if (t != RDR_TOK_TEXT && strcmp(x->name, "manifest") == 0) names = false;
        if (names) read_name(p, t);
        if (t != RDR_TOK_OPEN) continue;
        if (strcmp(x->name, "item") == 0) err = add_item(p);
        else if (strcmp(x->name, "itemref") == 0) err = add_page(p, &next);
    }
    for (uint32_t i = 0u; i < p->items && p->e->cover == RDR_NONE && p->cover != 0u; ++i) {
        if (p->item[i].id == p->cover && (p->item[i].what & ITEM_IMAGE) != 0u) p->e->cover = p->item[i].entry;
    }
    return close_part(p, err);
}

static ikb_err_t find_package(package_t *p, uint32_t *out)
{
    const rdr_zip_t *z = &p->e->zip;
    *out = RDR_NONE;
    const uint32_t entry = rdr_zip_find(z, rdr_path_hash("", "META-INF/container.xml", NULL));
    if (entry == RDR_NONE) return IKB_ERR_FORMAT;
    ikb_err_t err = open_part(p, entry);
    while (err == IKB_OK && *out == RDR_NONE) {
        const rdr_tok_t t = rdr_xml_next(&p->xml);
        if (t == RDR_TOK_END) break;
        if (t == RDR_TOK_OPEN && strcmp(p->xml.name, "rootfile") == 0 &&
            rdr_xml_attr(&p->xml, "full-path", p->value, sizeof(p->value))) {
            *out = rdr_zip_find(z, rdr_path_hash("", p->value, NULL));
        }
    }
    err = close_part(p, err);
    return err == IKB_OK && *out == RDR_NONE ? IKB_ERR_FORMAT : err;
}

/* Books under a publisher's lock list what is encrypted. Fonts are, often, in
 * books that are otherwise open. */
static ikb_err_t read_locks(package_t *p)
{
    rdr_zip_t *z = &p->e->zip;
    const uint32_t entry = rdr_zip_find(z, rdr_path_hash("", "META-INF/encryption.xml", NULL));
    if (entry == RDR_NONE) return IKB_OK;
    ikb_err_t err = open_part(p, entry);
    while (err == IKB_OK) {
        const rdr_tok_t t = rdr_xml_next(&p->xml);
        if (t == RDR_TOK_END) break;
        if (t != RDR_TOK_OPEN || strcmp(p->xml.name, "cipherreference") != 0 ||
            !rdr_xml_attr(&p->xml, "uri", p->value, sizeof(p->value))) {
            continue;
        }
        const uint32_t i = rdr_zip_find(z, rdr_path_hash("", p->value, NULL));
        if (i != RDR_NONE) z->entry[i].locked = true;
    }
    return close_part(p, err);
}

/* A part that is only damaged does not keep the book closed. */
static ikb_err_t unless_damaged(ikb_err_t err)
{
    return err == IKB_ERR_FORMAT || err == IKB_ERR_UNSUPPORTED || err == IKB_ERR_LIMIT ? IKB_OK : err;
}

static ikb_err_t read_book(package_t *p)
{
    rdr_epub_t *e = p->e;
    uint32_t entry = RDR_NONE;
    ikb_err_t err = unless_damaged(read_locks(p));
    if (err == IKB_OK) err = find_package(p, &entry);
    if (err == IKB_OK) err = read_package(p, entry);
    if (err == IKB_OK && e->chapters == 0u) err = IKB_ERR_FORMAT;
    for (uint32_t i = 0u; err == IKB_OK && i < e->chapters; ++i) {
        if (e->zip.entry[e->spine[i].entry].locked) err = IKB_ERR_UNSUPPORTED;
    }
    for (uint32_t i = 0u, sheets = 0u; err == IKB_OK && i < p->items; ++i) {
        if ((p->item[i].what & ITEM_SHEET) == 0u || ++sheets > MAX_SHEETS) continue;
        err = unless_damaged(rdr_css_read(&e->css, &e->zip, p->item[i].entry));
    }
    if (err == IKB_OK && p->nav != RDR_NONE) err = unless_damaged(read_nav(p));
    if (err == IKB_OK && p->ncx != RDR_NONE && e->toc_count == 0u) err = unless_damaged(read_ncx(p));
    if (err != IKB_OK) return err;
    e->prefix = (uint64_t *)e->alloc.alloc(e->alloc.ctx, ((size_t)e->chapters + 1u) * sizeof(*e->prefix));
    if (!e->prefix) return IKB_ERR_NOMEM;
    e->prefix[0] = 0u;
    for (uint32_t i = 0u; i < e->chapters; ++i) e->prefix[i + 1u] = e->prefix[i] + e->spine[i].bytes;
    if (e->toc_count == 0u) return IKB_OK;
    e->place = (rdr_place_t *)e->alloc.alloc(e->alloc.ctx, e->toc_count * sizeof(*e->place));
    if (!e->place) return IKB_ERR_NOMEM;
    for (uint32_t i = 0u; i < e->toc_count; ++i) {
        e->place[i] = (rdr_place_t){e->toc[i].id == 0u ? e->toc[i].chapter : RDR_NONE, 0u};
    }
    return IKB_OK;
}

bool rdr_epub_is(const ikb_io_t *io)
{
    uint8_t head[4];
    return io->read_at(io->ctx, 0u, head, sizeof(head)) == IKB_OK && memcmp(head, "PK\3\4", 4u) == 0;
}

ikb_err_t rdr_epub_open(rdr_epub_t *e, const ikb_io_t *io, const ikb_alloc_t *alloc, rd_source_t *out)
{
    *e = (rdr_epub_t){.alloc = *alloc, .cover = RDR_NONE};
    package_t *p = (package_t *)alloc->alloc(alloc->ctx, sizeof(*p));
    if (!p) return IKB_ERR_NOMEM;
    memset(p, 0, offsetof(package_t, xml));
    p->e = e;
    p->xml.in = NULL;
    p->xml.err = IKB_OK;
    p->nav = p->ncx = RDR_NONE;
    ikb_err_t err = rdr_zip_open(&e->zip, io, alloc);
    if (err == IKB_OK) err = read_book(p);
    alloc->free(alloc->ctx, p->item);
    alloc->free(alloc->ctx, p);
    *out = (rd_source_t){
        .chapter_count = chapter_count, .chapter_meta = chapter_meta, .open_chapter = open_chapter,
        .close_chapter = close_chapter, .ctx = e
    };
    return err;
}

void rdr_epub_close(rdr_epub_t *e)
{
    if (!e->alloc.free) return;
    void *const parts[] = {e->css.rule, e->spine, e->prefix, e->toc, e->titles, e->place};
    for (size_t i = 0u; i < sizeof(parts) / sizeof(parts[0]); ++i) e->alloc.free(e->alloc.ctx, parts[i]);
    rdr_zip_close(&e->zip);
    *e = (rdr_epub_t){0};
}
