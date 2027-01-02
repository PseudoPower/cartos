#include "rdr_epub.h"

#include <string.h>

#define MAX_RULES 4096u
#define SELECTOR  256u
#define BODY      512u

static bool blank(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

static char lower(char c) { return (char)(c >= 'A' && c <= 'Z' ? c | 0x20 : c); }

static bool same(const char *s, size_t n, const char *want)
{
    if (strlen(want) != n) return false;
    for (size_t i = 0u; i < n; ++i) {
        if (lower(s[i]) != want[i]) return false;
    }
    return true;
}

static void say(rdr_look_t *l, uint8_t what, bool on)
{
    l->set |= what;
    l->on = (uint8_t)(on ? l->on | what : l->on & ~what);
}

static void declaration(const char *key, size_t kn, const char *v, size_t vn, rdr_look_t *l)
{
    size_t word = 0u;
    while (word < vn && !blank(v[word]) && v[word] != '!') ++word;
    if (same(key, kn, "text-align")) {
        l->align = same(v, word, "center") ? IKB_ALIGN_CENTER : same(v, word, "right") ? IKB_ALIGN_RIGHT
                 : same(v, word, "left") ? IKB_ALIGN_LEFT : IKB_ALIGN_DEFAULT;
        say(l, RDR_CSS_ALIGN, l->align != IKB_ALIGN_DEFAULT);
    } else if (same(key, kn, "font-weight")) {
        say(l, RDR_CSS_BOLD, same(v, word, "bold") || same(v, word, "bolder") || (word == 3u && v[0] >= '6'));
    } else if (same(key, kn, "font-style")) {
        say(l, RDR_CSS_ITALIC, same(v, word, "italic") || same(v, word, "oblique"));
    } else if (same(key, kn, "display")) {
        say(l, RDR_CSS_HIDDEN, same(v, word, "none"));
    } else if (same(key, kn, "list-style") || same(key, kn, "list-style-type")) {
        say(l, RDR_CSS_PLAIN_LIST, same(v, word, "none"));
    }
}

void rdr_css_inline(const char *s, size_t len, rdr_look_t *look)
{
    for (size_t i = 0u; i < len;) {
        while (i < len && (blank(s[i]) || s[i] == ';')) ++i;
        const size_t key = i;
        while (i < len && s[i] != ':' && s[i] != ';') ++i;
        size_t key_end = i;
        while (key_end > key && blank(s[key_end - 1u])) --key_end;
        if (i == len || s[i] == ';') continue;
        ++i;
        while (i < len && blank(s[i])) ++i;
        const size_t value = i;
        while (i < len && s[i] != ';') ++i;
        declaration(s + key, key_end - key, s + value, i - value, look);
    }
}

static uint32_t name_hash(const char *s, size_t n, bool tag)
{
    uint64_t h = 0u;
    for (size_t i = 0u; i < n; ++i) {
        const char c = tag ? lower(s[i]) : s[i];
        h = rdr_hash(h, &c, 1u);
    }
    return n != 0u ? (uint32_t)h | 1u : 0u;
}

/* "p", ".title" and "p.title". Everything that looks at neighbours, ids or
 * states is left out: better plain than wrong. */
static bool selector(const char *s, size_t n, uint32_t *tag, uint32_t *cls)
{
    while (n != 0u && blank(s[0])) {
        ++s;
        --n;
    }
    while (n != 0u && blank(s[n - 1u])) --n;
    const char *dot = (const char *)memchr(s, '.', n);
    const size_t before = dot ? (size_t)(dot - s) : n;
    for (size_t i = 0u; i < n; ++i) {
        if (blank(s[i]) || strchr(">+~:#[*", s[i]) || (s[i] == '.' && i != before)) return false;
    }
    *tag = name_hash(s, before, true);
    *cls = dot ? name_hash(dot + 1, n - before - 1u, false) : 0u;
    return *tag != 0u || *cls != 0u;
}

static ikb_err_t add(rdr_css_t *css, const rdr_zip_t *z, uint32_t sheet, const char *s, size_t n, rdr_look_t look)
{
    while (n != 0u) {
        const char *comma = (const char *)memchr(s, ',', n);
        const size_t one = comma ? (size_t)(comma - s) : n;
        rdr_rule_t r = {.sheet = sheet, .look = look};
        if (selector(s, one, &r.tag, &r.cls) && css->count < MAX_RULES) {
            if (!rdr_grow(&z->alloc, (void **)&css->rule, sizeof(r), css->count, &css->cap)) return IKB_ERR_NOMEM;
            css->rule[css->count++] = r;
        }
        s += comma ? one + 1u : one;
        n -= comma ? one + 1u : one;
    }
    return IKB_OK;
}

typedef struct {
    rdr_stream_t *in;
    size_t        at, end;
    char          buf[1024];
    char          head[SELECTOR], body[BODY];
} sheet_t;

/* The next byte, or -1. */
static int next(sheet_t *s, ikb_err_t *err)
{
    if (s->at == s->end) {
        s->at = s->end = 0u;
        *err = rdr_stream_read(s->in, s->buf, sizeof(s->buf), &s->end);
        if (*err != IKB_OK || s->end == 0u) return -1;
    }
    return (unsigned char)s->buf[s->at++];
}

ikb_err_t rdr_css_read(rdr_css_t *css, const rdr_zip_t *z, uint32_t entry)
{
    sheet_t *s = (sheet_t *)z->alloc.alloc(z->alloc.ctx, sizeof(*s));
    if (!s) return IKB_ERR_NOMEM;
    s->at = s->end = 0u;
    ikb_err_t err = rdr_stream_open(z, entry, &s->in);
    size_t head = 0u, body = 0u;
    uint32_t depth = 0u;
    int c = err == IKB_OK ? next(s, &err) : -1, last = 0;
    while (c >= 0) {
        if (last == '/' && c == '*') { /* a comment; its slash is already stored */
            if (depth == 0u && head > 0u) --head;
            if (depth != 0u && body > 0u) --body;
            for (last = 0; (c = next(s, &err)) >= 0 && !(last == '*' && c == '/'); last = c) {}
            last = 0;
            c = next(s, &err);
            continue;
        }
        if (c == '{') {
            if (depth == 0u && head > 0u && s->head[0] == '@' && head > 6u && memcmp(s->head, "@media", 6u) == 0) {
                head = 0u; /* its rules count, its closing brace does not */
            } else {
                ++depth;
                body = 0u;
            }
        } else if (c == '}') {
            if (depth == 1u) {
                rdr_look_t look = {0};
                rdr_css_inline(s->body, body, &look);
                if (look.set != 0u && head < SELECTOR && s->head[0] != '@') {
                    err = add(css, z, entry, s->head, head, look);
                    if (err != IKB_OK) break;
                }
            }
            if (depth != 0u) --depth;
            if (depth == 0u) head = 0u;
        } else if (depth != 0u) {
            if (depth == 1u && body < BODY) s->body[body++] = (char)c;
        } else if (c == ';') {
            head = 0u; /* @import and the like */
        } else if (head < SELECTOR && (head != 0u || !blank((char)c))) {
            s->head[head++] = (char)c;
        }
        last = c;
        c = next(s, &err);
    }
    rdr_stream_close(s->in);
    z->alloc.free(z->alloc.ctx, s);
    return err;
}

static void merge(rdr_look_t *to, const rdr_look_t *from)
{
    to->set |= from->set;
    to->on = (uint8_t)((to->on & ~from->set) | (from->on & from->set));
    if ((from->set & RDR_CSS_ALIGN) != 0u) to->align = from->align;
}

void rdr_css_look(const rdr_css_t *css, const uint32_t *sheet, uint32_t sheets, const char *tag,
                  const char *classes, rdr_look_t *look)
{
    if (css->count == 0u || sheets == 0u) return;
    uint32_t cls[6], n = 0u;
    for (const char *p = classes; *p != '\0' && n < 6u;) {
        while (blank(*p)) ++p;
        const char *start = p;
        while (*p != '\0' && !blank(*p)) ++p;
        if (p != start) cls[n++] = name_hash(start, (size_t)(p - start), false);
    }
    const uint32_t t = name_hash(tag, strlen(tag), true);
    /* Tags first, then classes, which weigh more. */
    for (uint32_t pass = 0u; pass < (n != 0u ? 2u : 1u); ++pass) {
        for (uint32_t i = 0u; i < css->count; ++i) {
            const rdr_rule_t *r = &css->rule[i];
            if ((r->cls != 0u) != (pass == 1u) || (r->tag != 0u && r->tag != t)) continue;
            bool match = pass == 0u;
            for (uint32_t k = 0u; k < n && !match; ++k) match = cls[k] == r->cls;
            if (!match) continue;
            uint32_t k = 0u;
            while (k < sheets && sheet[k] != r->sheet) ++k;
            if (k < sheets) merge(look, &r->look);
        }
    }
}
