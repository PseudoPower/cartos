#include "rdr_epub.h"

#include <string.h>

/* ---- Characters ---- */

size_t rdr_utf8_put(uint32_t cp, char out[4])
{
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1u;
    }
    const size_t n = cp < 0x800u ? 2u : cp < 0x10000u ? 3u : 4u;
    for (size_t i = n - 1u; i > 0u; --i, cp >>= 6) out[i] = (char)(0x80u | (cp & 0x3Fu));
    out[0] = (char)((n == 2u ? 0xC0u : n == 3u ? 0xE0u : 0xF0u) | cp);
    return n;
}

static bool scalar(uint32_t cp) { return cp != 0u && cp <= 0x10FFFFu && (cp < 0xD800u || cp > 0xDFFFu); }

static uint32_t utf8_get(const uint8_t *s, size_t len, size_t *pos)
{
    const uint8_t c = s[(*pos)++];
    if (c < 0x80u) return c;
    const size_t more = c >= 0xC2u && c < 0xE0u ? 1u : (c & 0xF0u) == 0xE0u ? 2u : c >= 0xF0u && c < 0xF5u ? 3u : 0u;
    if (more == 0u || more > len - *pos) return 0u;
    uint32_t cp = c & (0x3Fu >> more);
    for (size_t i = 0u; i < more; ++i) {
        if ((s[*pos + i] & 0xC0u) != 0x80u) return 0u;
        cp = cp << 6 | (s[*pos + i] & 0x3Fu);
    }
    if ((more == 2u && cp < 0x800u) || (more == 3u && cp < 0x10000u) || !scalar(cp)) return 0u;
    *pos += more;
    return cp;
}

static const struct {
    char     name[8];
    uint16_t cp;
} entities[] = {
    {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", 0xA0}, {"middot", 0xB7},
    {"mdash", 0x2014}, {"ndash", 0x2013}, {"hellip", 0x2026}, {"lsquo", 0x2018}, {"rsquo", 0x2019},
    {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"laquo", 0xAB}, {"raquo", 0xBB}, {"bull", 0x2022},
    {"ensp", 0x2002}, {"emsp", 0x2003}, {"thinsp", 0x2009}, {"shy", 0xAD}, {"copy", 0xA9}, {"reg", 0xAE},
    {"trade", 0x2122}, {"deg", 0xB0}, {"times", 0xD7}, {"divide", 0xF7}, {"plusmn", 0xB1}, {"frac12", 0xBD},
    {"eacute", 0xE9}, {"egrave", 0xE8}, {"agrave", 0xE0}, {"ccedil", 0xE7}, {"auml", 0xE4}, {"ouml", 0xF6},
    {"uuml", 0xFC}, {"szlig", 0xDF}, {"zwj", 0x200D}, {"zwnj", 0x200C}, {"larr", 0x2190}, {"rarr", 0x2192},
    {"uarr", 0x2191}, {"darr", 0x2193}, {"sect", 0xA7}, {"para", 0xB6}, {"yen", 0xA5}, {"pound", 0xA3}
};

static uint32_t entity(const char *s, size_t len, size_t *used)
{
    size_t n = 1u;
    while (n < len && n < 12u && s[n] != ';') ++n;
    if (n >= len || s[n] != ';' || n < 2u) return 0u;
    *used = n + 1u;
    if (s[1] == '#') {
        const bool wide = n > 2u && (s[2] | 0x20) == 'x';
        uint32_t v = 0u;
        for (size_t i = wide ? 3u : 2u; i < n; ++i) {
            const char c = (char)(s[i] | 0x20);
            const uint32_t d = s[i] >= '0' && s[i] <= '9' ? (uint32_t)(s[i] - '0')
                             : c >= 'a' && c <= 'f' ? (uint32_t)(c - 'a') + 10u : 99u;
            if (d >= (wide ? 16u : 10u) || v > 0x10FFFFu) return 0u;
            v = v * (wide ? 16u : 10u) + d;
        }
        return scalar(v) ? v : 0u;
    }
    for (size_t i = 0u; i < sizeof(entities) / sizeof(entities[0]); ++i) {
        if (strlen(entities[i].name) == n - 1u && memcmp(entities[i].name, s + 1, n - 1u) == 0) return entities[i].cp;
    }
    return 0u;
}

uint32_t rdr_xml_char(const char *s, size_t len, size_t *pos, bool raw)
{
    if (s[*pos] == '&' && !raw) {
        size_t used = 0u;
        const uint32_t cp = entity(s + *pos, len - *pos, &used);
        *pos += cp != 0u ? used : 1u;
        return cp != 0u ? cp : '&';
    }
    return utf8_get((const uint8_t *)s, len, pos);
}

/* ---- Buffer ---- */

ikb_err_t rdr_xml_open(rdr_xml_t *x, const rdr_zip_t *z, uint32_t entry)
{
    memset(x, 0, offsetof(rdr_xml_t, buf));
    return rdr_stream_open(z, entry, &x->in);
}

void rdr_xml_close(rdr_xml_t *x)
{
    rdr_stream_close(x->in);
    x->in = NULL;
}

/* More bytes behind those not used yet. False when there are none or no room. */
static bool fill(rdr_xml_t *x)
{
    if (x->at != 0u) {
        memmove(x->buf, x->buf + x->at, x->end - x->at);
        x->base += (uint32_t)x->at;
        x->end -= x->at;
        x->at = 0u;
    }
    if (x->eof || x->end == RDR_XML_BUF) return false;
    size_t got = 0u;
    const size_t want = RDR_XML_BUF - x->end;
    x->err = rdr_stream_read(x->in, x->buf + x->end, want, &got);
    x->eof = x->err != IKB_OK || got < want;
    x->end += got;
    return got != 0u;
}

static bool have(rdr_xml_t *x, size_t n)
{
    while (x->end - x->at < n) {
        if (!fill(x)) return false;
    }
    return true;
}

static bool starts(rdr_xml_t *x, const char *s)
{
    const size_t n = strlen(s);
    return have(x, n) && memcmp(x->buf + x->at, s, n) == 0;
}

static void skip_past(rdr_xml_t *x, const char *s)
{
    const size_t n = strlen(s);
    while (have(x, n)) {
        const char *p = (const char *)memchr(x->buf + x->at, s[0], x->end - x->at - n + 1u);
        if (!p) {
            x->at = x->end - n + 1u;
            continue;
        }
        x->at = (size_t)(p - x->buf);
        if (memcmp(p, s, n) == 0) {
            x->at += n;
            return;
        }
        ++x->at;
    }
    x->at = x->end;
}

static bool letter(char c)
{
    c = (char)(c | 0x20);
    return c >= 'a' && c <= 'z';
}

void rdr_xml_skip_raw(rdr_xml_t *x)
{
    char name[sizeof(x->name)];
    memcpy(name, x->name, sizeof(name));
    const size_t n = strlen(name);
    for (;;) {
        skip_past(x, "</");
        if (!have(x, n)) return;
        size_t i = 0u;
        while (i < n && (char)(x->buf[x->at + i] | 0x20) == name[i]) ++i;
        if (i == n) break;
    }
    skip_past(x, ">");
}

/* ---- Tokens ---- */

static rdr_tok_t text_token(rdr_xml_t *x, size_t n)
{
    x->text = x->buf + x->at;
    x->len = n;
    x->at += n;
    return RDR_TOK_TEXT;
}

/* Text that the buffer ends in: no character or entity may be torn. */
static size_t whole(const char *s, size_t n)
{
    size_t keep = n;
    for (size_t back = 1u; back <= 3u && back < n; ++back) {
        const uint8_t c = (uint8_t)s[n - back];
        if (c < 0x80u) break;
        if (c >= 0xC0u) {
            keep = n - back;
            break;
        }
    }
    for (size_t back = 1u; back <= 12u && back < keep; ++back) {
        if (s[keep - back] == ';') break;
        if (s[keep - back] == '&') return keep - back;
    }
    return keep;
}

static size_t tag_end(const rdr_xml_t *x)
{
    char quote = 0;
    for (size_t i = x->at + 1u; i < x->end; ++i) {
        const char c = x->buf[i];
        if (quote != 0) {
            if (c == quote) quote = 0;
        } else if (c == '>') {
            return i;
        } else if ((c == '"' || c == '\'') && x->buf[i - 1u] == '=') {
            quote = c;
        }
    }
    return 0u;
}

static rdr_tok_t tag_token(rdr_xml_t *x)
{
    size_t end = tag_end(x);
    while (end == 0u && fill(x)) end = tag_end(x);
    const bool cut = end == 0u;
    if (cut) end = x->end;
    const bool closing = x->buf[x->at + 1u] == '/';
    size_t i = x->at + (closing ? 2u : 1u), n = 0u;
    for (; i < end; ++i) {
        const char c = x->buf[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '/' || c == '>') break;
        if (c == ':') n = 0u;
        else if (n + 1u < sizeof(x->name)) x->name[n++] = (char)(c >= 'A' && c <= 'Z' ? c | 0x20 : c);
    }
    x->name[n] = '\0';
    x->empty = !closing && !cut && x->buf[end - 1u] == '/';
    x->attrs = x->buf + i;
    x->attrs_len = end - i;
    x->cut = cut;
    x->at = cut ? end : end + 1u;
    return closing ? RDR_TOK_CLOSE : RDR_TOK_OPEN;
}

rdr_tok_t rdr_xml_next(rdr_xml_t *x)
{
    if (x->cut) {
        x->cut = false;
        skip_past(x, ">");
    }
    for (;;) {
        if (!have(x, 1u)) return RDR_TOK_END;
        x->offset = x->base + (uint32_t)x->at;
        x->raw = x->cdata;
        if (x->cdata) {
            const char *p = (const char *)memchr(x->buf + x->at, ']', x->end - x->at);
            const size_t n = p ? (size_t)(p - x->buf) - x->at : whole(x->buf + x->at, x->end - x->at);
            if (n != 0u) return text_token(x, n);
            if (starts(x, "]]>")) {
                x->cdata = false;
                x->at += 3u;
                continue;
            }
            return text_token(x, 1u);
        }
        if (x->buf[x->at] == '<' && have(x, 2u)) {
            const char c = x->buf[x->at + 1u];
            if (letter(c) || (c == '/' && have(x, 3u) && letter(x->buf[x->at + 2u]))) {
                x->offset = x->base + (uint32_t)x->at;
                return tag_token(x);
            }
            if (starts(x, "<!--")) {
                x->at += 4u;
                skip_past(x, "-->");
                continue;
            }
            if (starts(x, "<![CDATA[")) {
                x->cdata = true;
                x->at += 9u;
                continue;
            }
            if (c == '?' || c == '!' || c == '/') {
                skip_past(x, c == '?' ? "?>" : ">");
                continue;
            }
        }
        for (;;) {
            const size_t left = x->end - x->at;
            const char *p = left > 1u ? (const char *)memchr(x->buf + x->at + 1u, '<', left - 1u) : NULL;
            if (p) return text_token(x, (size_t)(p - x->buf) - x->at);
            if (x->eof) return text_token(x, left);
            if (left == RDR_XML_BUF) return text_token(x, whole(x->buf + x->at, left));
            if (!fill(x) && !x->eof) return text_token(x, x->end - x->at);
        }
    }
}

/* ---- Attributes ---- */

static bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '/'; }

static bool named(const char *s, size_t n, const char *want)
{
    const char *colon = strchr(want, ':') ? NULL : (const char *)memchr(s, ':', n);
    if (colon) {
        n -= (size_t)(colon + 1 - s);
        s = colon + 1;
    }
    if (strlen(want) != n) return false;
    for (size_t i = 0u; i < n; ++i) {
        if ((s[i] >= 'A' && s[i] <= 'Z' ? s[i] | 0x20 : s[i]) != want[i]) return false;
    }
    return true;
}

bool rdr_xml_attr(const rdr_xml_t *x, const char *name, char *out, size_t cap)
{
    const char *s = x->attrs, *end = s + x->attrs_len;
    out[0] = '\0';
    while (s < end) {
        while (s < end && space(*s)) ++s;
        const char *key = s;
        while (s < end && !space(*s) && *s != '=') ++s;
        const size_t key_len = (size_t)(s - key);
        while (s < end && space(*s) && *s != '/') ++s;
        if (s == end || *s != '=') {
            if (key_len == 0u) ++s;
            continue; /* no value */
        }
        ++s;
        while (s < end && space(*s) && *s != '/') ++s;
        const char quote = s < end && (*s == '"' || *s == '\'') ? *s++ : ' ';
        const char *value = s;
        while (s < end && (quote != ' ' ? *s != quote : !space(*s) || *s == '/')) ++s;
        const size_t len = (size_t)(s - value);
        if (s < end) ++s;
        if (!named(key, key_len, name)) continue;
        size_t n = 0u;
        for (size_t i = 0u; i < len;) {
            const uint32_t cp = rdr_xml_char(value, len, &i, false);
            char utf8[4];
            const size_t k = cp != 0u ? rdr_utf8_put(cp, utf8) : 0u;
            if (n + k >= cap) break;
            memcpy(out + n, utf8, k);
            n += k;
        }
        out[n] = '\0';
        return true;
    }
    return false;
}

bool rdr_word_in(const char *list, const char *word)
{
    const size_t n = strlen(word);
    for (const char *p = list; (p = strstr(p, word)) != NULL; p += n) {
        if ((p == list || space(p[-1])) && (p[n] == '\0' || space(p[n]))) return true;
    }
    return false;
}
