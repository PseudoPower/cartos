#include "rdr_epub.h"

#include "rdr_inflate.h"

#include <string.h>

#define MAX_ENTRIES 20000u
#define LISTED      46u /* fixed part of an entry in the directory */
#define CHUNK       4096u

static uint32_t u16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16; }

bool rdr_grow(const ikb_alloc_t *alloc, void **array, size_t size, uint32_t n, uint32_t *cap)
{
    if (n < *cap) return true;
    const uint32_t want = *cap < 16u ? 32u : *cap + *cap / 2u;
    if (want <= n || size > SIZE_MAX / want) return false;
    uint8_t *p = (uint8_t *)alloc->alloc(alloc->ctx, size * want);
    if (!p) return false;
    if (*array) memcpy(p, *array, size * *cap);
    memset(p + size * *cap, 0, size * (want - *cap));
    alloc->free(alloc->ctx, *array);
    *array = p;
    *cap = want;
    return true;
}

uint64_t rdr_hash(uint64_t h, const void *data, size_t n)
{
    const uint8_t *p = (const uint8_t *)data;
    if (h == 0u) h = 14695981039346656037u;
    for (size_t i = 0u; i < n; ++i) h = (h ^ p[i]) * 1099511628211u;
    return h != 0u ? h : 1u;
}

/* ---- Names ---- */

static int hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c = (char)(c | 0x20);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* One byte of a link; *i moves on. */
static uint8_t link_byte(const char *s, size_t len, size_t *i)
{
    if (s[*i] == '%' && *i + 2u < len && hex(s[*i + 1u]) >= 0 && hex(s[*i + 2u]) >= 0) {
        const int v = hex(s[*i + 1u]) * 16 + hex(s[*i + 2u]);
        *i += 3u;
        return (uint8_t)v;
    }
    return (uint8_t)s[(*i)++];
}

typedef struct {
    uint64_t at[32]; /* the hash before each segment */
    uint32_t depth;
    uint64_t hash;
    char     dots[3];
    uint32_t len; /* of the segment */
} walk_t;

static void walk_end(walk_t *w)
{
    const bool here = w->len == 1u && w->dots[0] == '.';
    const bool up = w->len == 2u && w->dots[0] == '.' && w->dots[1] == '.';
    if (here || up) {
        if (up && w->depth > 1u) --w->depth;
        w->hash = w->at[w->depth - 1u];
    } else if (w->len != 0u && w->depth < 32u) {
        w->at[w->depth++] = w->hash;
    }
    w->len = 0u;
}

static void walk_byte(walk_t *w, uint8_t c)
{
    if (c == '/' || c == '\\') {
        walk_end(w);
        return;
    }
    if (w->len == 0u && w->depth > 1u) w->hash = rdr_hash(w->hash, "/", 1u);
    if (w->len < sizeof(w->dots)) w->dots[w->len] = (char)c;
    ++w->len;
    if (c >= 'A' && c <= 'Z') c |= 0x20u;
    w->hash = rdr_hash(w->hash, &c, 1u);
}

uint64_t rdr_path_hash(const char *from, const char *href, uint32_t *fragment)
{
    if (fragment) *fragment = 0u;
    while (*href == ' ' || *href == '\n' || *href == '\t') ++href;
    const char *hash = strchr(href, '#');
    size_t len = hash ? (size_t)(hash - href) : strlen(href);
    if (hash && fragment) {
        ++hash;
        const size_t n = strlen(hash);
        uint64_t h = 0u;
        for (size_t i = 0u; i < n;) {
            const uint8_t c = link_byte(hash, n, &i);
            h = rdr_hash(h, &c, 1u);
        }
        *fragment = (uint32_t)h;
    }
    const char *query = (const char *)memchr(href, '?', len);
    if (query) len = (size_t)(query - href);
    while (len > 0u && (href[len - 1u] == ' ' || href[len - 1u] == '\n')) --len;
    const char *colon = (const char *)memchr(href, ':', len), *slash = (const char *)memchr(href, '/', len);
    if (colon && (!slash || colon < slash)) return 0u; /* http: and the like */

    walk_t w = {.depth = 1u};
    size_t dir = strlen(from);
    if (len != 0u) { /* else the same file */
        while (dir > 0u && from[dir - 1u] != '/') --dir;
        if (href[0] == '/') dir = 0u;
    }
    for (size_t i = 0u; i < dir; ++i) walk_byte(&w, (uint8_t)from[i]);
    for (size_t i = 0u; i < len;) walk_byte(&w, link_byte(href, len, &i));
    walk_end(&w);
    return w.depth > 1u ? w.hash : 0u;
}

/* ---- Directory ---- */

/* The record at the very end, behind which there may be a comment. */
static ikb_err_t find_end(const ikb_io_t *io, uint8_t *buf, uint64_t size, uint32_t *at, uint32_t *bytes,
                          uint32_t *count)
{
    for (uint64_t back = 0u; back < 65536u + 22u && back < size; back += CHUNK - 22u) {
        const uint64_t end = size - back;
        const size_t n = end < CHUNK ? (size_t)end : CHUNK;
        const ikb_err_t err = io->read_at(io->ctx, end - n, buf, n);
        if (err != IKB_OK) return err;
        for (size_t i = n; i >= 22u; --i) {
            const uint8_t *p = buf + i - 22u;
            if (memcmp(p, "PK\5\6", 4u) != 0) continue;
            *count = u16(p + 10);
            *bytes = u32(p + 12);
            *at = u32(p + 16);
            if (*at == UINT32_MAX || *count == 0xFFFFu) return IKB_ERR_UNSUPPORTED; /* more than 4 GB */
            if ((uint64_t)*at + *bytes > size) return IKB_ERR_FORMAT;
            return IKB_OK;
        }
    }
    return IKB_ERR_FORMAT;
}

static void sort(rdr_entry_t *e, uint32_t n)
{
    for (uint32_t gap = n / 2u; gap > 0u; gap = gap == 2u ? 1u : gap * 5u / 11u) {
        for (uint32_t i = gap; i < n; ++i) {
            const rdr_entry_t x = e[i];
            uint32_t k = i;
            while (k >= gap && e[k - gap].name > x.name) {
                e[k] = e[k - gap];
                k -= gap;
            }
            e[k] = x;
        }
    }
}

static ikb_err_t read_directory(rdr_zip_t *z, uint8_t *buf, uint32_t at, uint32_t bytes)
{
    const uint64_t end = (uint64_t)at + bytes;
    uint64_t pos = at;
    size_t have = 0u, used = 0u;
    for (uint32_t i = 0u; i < z->count;) {
        const size_t left = have - used;
        const size_t name = left >= LISTED ? u16(buf + used + 28u) : 0u;
        if (left < LISTED + name) { /* the next piece, from this entry on */
            pos += used;
            have = end - pos < CHUNK ? (size_t)(end - pos) : CHUNK;
            used = 0u;
            if (have < LISTED) return IKB_ERR_FORMAT;
            const ikb_err_t err = z->io->read_at(z->io->ctx, pos, buf, have);
            if (err != IKB_OK) return err;
            if (memcmp(buf, "PK\1\2", 4u) != 0 || have < LISTED + u16(buf + 28)) return IKB_ERR_FORMAT;
            continue;
        }
        const uint8_t *p = buf + used;
        if (memcmp(p, "PK\1\2", 4u) != 0) return IKB_ERR_FORMAT;
        rdr_entry_t *e = &z->entry[i++];
        *e = (rdr_entry_t){
            .at = u32(p + 42), .packed = u32(p + 20), .size = u32(p + 24), .crc = u32(p + 16),
            .listed = (uint32_t)(pos + used), .method = (uint16_t)u16(p + 10), .locked = (p[8] & 1u) != 0u
        };
        walk_t w = {.depth = 1u};
        for (size_t k = 0u; k < name; ++k) walk_byte(&w, p[LISTED + k]);
        walk_end(&w);
        e->name = w.hash;
        /* What follows the name may be longer than the piece. */
        const size_t skip = LISTED + name + u16(p + 30) + u16(p + 32);
        if (skip <= left) {
            used += skip;
        } else {
            pos += used + skip;
            have = used = 0u;
            if (pos > end) return IKB_ERR_FORMAT;
        }
    }
    return IKB_OK;
}

ikb_err_t rdr_zip_open(rdr_zip_t *z, const ikb_io_t *io, const ikb_alloc_t *alloc)
{
    *z = (rdr_zip_t){.io = io, .alloc = *alloc};
    uint64_t size = 0u;
    ikb_err_t err = io->get_size(io->ctx, &size);
    if (err != IKB_OK) return err;
    uint8_t *buf = (uint8_t *)alloc->alloc(alloc->ctx, CHUNK);
    if (!buf) return IKB_ERR_NOMEM;
    uint32_t at = 0u, bytes = 0u;
    err = find_end(io, buf, size, &at, &bytes, &z->count);
    if (err == IKB_OK && (z->count == 0u || z->count > MAX_ENTRIES || z->count > bytes / LISTED)) err = IKB_ERR_FORMAT;
    if (err == IKB_OK) {
        z->entry = (rdr_entry_t *)alloc->alloc(alloc->ctx, z->count * sizeof(*z->entry));
        err = z->entry ? read_directory(z, buf, at, bytes) : IKB_ERR_NOMEM;
    }
    alloc->free(alloc->ctx, buf);
    if (err == IKB_OK) sort(z->entry, z->count);
    else rdr_zip_close(z);
    return err;
}

void rdr_zip_close(rdr_zip_t *z)
{
    if (z->entry) z->alloc.free(z->alloc.ctx, z->entry);
    z->entry = NULL;
    z->count = 0u;
}

uint32_t rdr_zip_find(const rdr_zip_t *z, uint64_t name)
{
    uint32_t lo = 0u, hi = z->count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if (z->entry[mid].name < name) lo = mid + 1u;
        else hi = mid;
    }
    return name != 0u && lo < z->count && z->entry[lo].name == name ? lo : RDR_NONE;
}

ikb_err_t rdr_zip_name(const rdr_zip_t *z, uint32_t entry, char out[RDR_PATH_MAX])
{
    uint8_t head[LISTED];
    const uint64_t at = z->entry[entry].listed;
    ikb_err_t err = z->io->read_at(z->io->ctx, at, head, sizeof(head));
    const size_t n = err == IKB_OK ? u16(head + 28) : 0u;
    if (n >= RDR_PATH_MAX) err = IKB_ERR_LIMIT;
    if (err == IKB_OK && n != 0u) err = z->io->read_at(z->io->ctx, at + LISTED, out, n);
    out[err == IKB_OK ? n : 0u] = '\0';
    return err;
}

/* ---- Streams ---- */

struct rdr_stream {
    const rdr_zip_t   *zip;
    uint64_t           at;     /* of what is still packed */
    uint32_t           packed; /* and how much there is */
    uint32_t           left;   /* unpacked */
    bool               stored;
    /* Only when compressed. */
    size_t             in_at, in_len;
    size_t             ready_at, ready; /* in window, not yet handed out */
    size_t             fill;            /* where the window goes on */
    tinfl_status       status;
    tinfl_decompressor inflate;
    uint8_t            in[CHUNK];
    uint8_t            window[TINFL_LZ_DICT_SIZE];
};

ikb_err_t rdr_stream_open(const rdr_zip_t *z, uint32_t entry, rdr_stream_t **out)
{
    *out = NULL;
    if (entry >= z->count) return IKB_ERR_NOT_FOUND;
    const rdr_entry_t *e = &z->entry[entry];
    if (e->locked || (e->method != 0u && e->method != MZ_DEFLATED)) return IKB_ERR_UNSUPPORTED;
    uint8_t head[30];
    ikb_err_t err = z->io->read_at(z->io->ctx, e->at, head, sizeof(head));
    if (err != IKB_OK) return err;
    if (memcmp(head, "PK\3\4", 4u) != 0 || (e->method == 0u && e->packed != e->size)) return IKB_ERR_FORMAT;
    const bool stored = e->method == 0u;
    rdr_stream_t *s = (rdr_stream_t *)z->alloc.alloc(z->alloc.ctx, stored ? offsetof(rdr_stream_t, inflate) : sizeof(*s));
    if (!s) return IKB_ERR_NOMEM;
    memset(s, 0, offsetof(rdr_stream_t, inflate));
    s->zip = z;
    s->at = (uint64_t)e->at + sizeof(head) + u16(head + 26) + u16(head + 28);
    s->packed = e->packed;
    s->left = e->size;
    s->stored = stored;
    if (!stored) {
        tinfl_init(&s->inflate);
        s->status = TINFL_STATUS_NEEDS_MORE_INPUT;
    }
    *out = s;
    return IKB_OK;
}

void rdr_stream_close(rdr_stream_t *s)
{
    if (s) s->zip->alloc.free(s->zip->alloc.ctx, s);
}

static ikb_err_t take(rdr_stream_t *s, void *buf, size_t n)
{
    const ikb_err_t err = s->zip->io->read_at(s->zip->io->ctx, s->at, buf, n);
    s->at += n;
    s->packed -= (uint32_t)n;
    return err;
}

/* Puts something into ready, unless the data has ended. */
static ikb_err_t inflate_more(rdr_stream_t *s)
{
    while (s->ready == 0u && s->status > TINFL_STATUS_DONE) {
        if (s->in_at == s->in_len && s->packed != 0u) {
            s->in_len = s->packed < CHUNK ? s->packed : CHUNK;
            s->in_at = 0u;
            const ikb_err_t err = take(s, s->in, s->in_len);
            if (err != IKB_OK) return err;
        }
        size_t in = s->in_len - s->in_at, got = TINFL_LZ_DICT_SIZE - s->fill;
        s->status = tinfl_decompress(&s->inflate, s->in + s->in_at, &in, s->window, s->window + s->fill, &got,
                                     s->packed != 0u ? TINFL_FLAG_HAS_MORE_INPUT : 0u);
        s->in_at += in;
        s->ready_at = s->fill;
        s->ready = got;
        s->fill = (s->fill + got) & (TINFL_LZ_DICT_SIZE - 1u);
    }
    return s->status < TINFL_STATUS_DONE && s->ready == 0u ? IKB_ERR_FORMAT : IKB_OK;
}

ikb_err_t rdr_stream_read(rdr_stream_t *s, void *buf, size_t n, size_t *out_n)
{
    *out_n = 0u;
    if (n > s->left) n = s->left;
    if (s->stored) {
        const ikb_err_t err = n != 0u ? take(s, buf, n) : IKB_OK;
        if (err == IKB_OK) *out_n = n;
        s->left -= (uint32_t)n;
        return err;
    }
    while (*out_n < n) {
        const ikb_err_t err = inflate_more(s);
        if (err != IKB_OK) return err;
        if (s->ready == 0u) return IKB_ERR_FORMAT; /* shorter than promised */
        const size_t part = s->ready < n - *out_n ? s->ready : n - *out_n;
        memcpy((uint8_t *)buf + *out_n, s->window + s->ready_at, part);
        s->ready_at += part;
        s->ready -= part;
        s->left -= (uint32_t)part;
        *out_n += part;
    }
    return IKB_OK;
}
