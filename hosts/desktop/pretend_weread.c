#include "pretend_weread.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

#define CODE_MODULES 29u
#define CODE_SIDE    (CODE_MODULES * 10u)

typedef struct {
    char  *p;
    size_t len, cap;
} out_t;

static void put(out_t *o, const void *data, size_t n)
{
    if (o->len + n + 1u > o->cap) {
        o->cap = (o->len + n + 1u) * 2u;
        o->p = (char *)realloc(o->p, o->cap);
        if (!o->p) abort();
    }
    memcpy(o->p + o->len, data, n);
    o->len += n;
    o->p[o->len] = '\0';
}

static void say(out_t *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(out_t *o, const char *fmt, ...)
{
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof(line)) abort();
    put(o, line, (size_t)n);
}

/* ---- The code to scan: not a real one ---- */

static void be32(uint8_t *p, uint32_t v)
{
    for (uint32_t i = 0u; i < 4u; ++i) p[i] = (uint8_t)(v >> (24u - 8u * i));
}

static void png_chunk(out_t *o, const char *name, const uint8_t *data, uint32_t n)
{
    uint8_t w[4];
    be32(w, n);
    put(o, w, 4u);
    const size_t from = o->len;
    put(o, name, 4u);
    put(o, data, n);
    be32(w, (uint32_t)crc32(0u, (const Bytef *)o->p + from, (uInt)(n + 4u)));
    put(o, w, 4u);
}

static bool is_black(uint32_t x, uint32_t y)
{
    const uint32_t last = CODE_MODULES - 1u;
    if (x < 2u || y < 2u || x > last - 2u || y > last - 2u) return false;
    const uint32_t ex = x < CODE_MODULES / 2u ? x - 2u : last - 2u - x, ey = y < CODE_MODULES / 2u ? y - 2u : last - 2u - y;
    if (ex < 8u && ey < 8u && !(x > last / 2u && y > last / 2u)) { /* the three eyes */
        const uint32_t dx = ex > 3u ? ex - 3u : 3u - ex, dy = ey > 3u ? ey - 3u : 3u - ey, d = dx > dy ? dx : dy;
        return d == 3u || d <= 1u;
    }
    return ((x * 7u + y * 13u + x * y * 3u) % 11u) < 5u;
}

static void make_code(out_t *o)
{
    static uint8_t raw[CODE_SIDE * (CODE_SIDE + 1u)], packed[sizeof(raw) + 1024u];
    for (uint32_t y = 0u; y < CODE_SIDE; ++y) {
        uint8_t *row = raw + y * (CODE_SIDE + 1u);
        row[0] = 0u;
        for (uint32_t x = 0u; x < CODE_SIDE; ++x) row[1u + x] = is_black(x / 10u, y / 10u) ? 0u : 255u;
    }
    uLongf n = sizeof(packed);
    if (compress(packed, &n, raw, sizeof(raw)) != Z_OK) abort();
    uint8_t head[13] = {0};
    be32(head, CODE_SIDE);
    be32(head + 4, CODE_SIDE);
    head[8] = 8u;
    put(o, "\x89PNG\r\n\x1a\n", 8u);
    png_chunk(o, "IHDR", head, sizeof(head));
    png_chunk(o, "IDAT", packed, (uint32_t)n);
    png_chunk(o, "IEND", packed, 0u);
}

static void put_base64(out_t *o, const uint8_t *p, size_t n)
{
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (size_t i = 0u; i < n; i += 3u) {
        const uint32_t v = (uint32_t)p[i] << 16 | (i + 1u < n ? (uint32_t)p[i + 1u] << 8 : 0u) | (i + 2u < n ? p[i + 2u] : 0u);
        const char four[4] = {digits[v >> 18], digits[v >> 12 & 63u], i + 1u < n ? digits[v >> 6 & 63u] : '=',
                              i + 2u < n ? digits[v & 63u] : '='};
        put(o, four, 4u);
    }
}

/* ---- Books ---- */

static const char quoted[] = "渡船从来不等人，可是撑船的人会等。";
static const char lonely[] = "灯一盏一盏灭了。";

static void chapter_html(out_t *o, uint32_t book, uint32_t uid)
{
    say(o, "<?xml version=\"1.0\" encoding=\"UTF-8\"?><html><head><title>t</title></head><body>");
    if (book == 1002u) {
        say(o, "<h1>Chapter %u</h1>", uid);
        for (uint32_t i = 1u; i <= 24u; ++i) {
            say(o, "<p>Evening %u. The ferry crossed the river before the lanterns were lit, and nobody on the bank "
                   "remembered who had paid the reluctant ferryman.</p>", i);
        }
    } else {
        say(o, "<h1>第%u夜</h1>", uid);
        say(o, "<p>老人把缆绳绕了两圈，坐下来抽烟。<b>%s</b>这话他说过许多遍。</p>", quoted);
        for (uint32_t i = 1u; i <= 24u; ++i) {
            say(o, "<p>第%u段。河水在脚下慢慢地走，对岸的人家开始做饭，烟从屋顶上升起来，又被风压低，贴着水面散开。</p>", i);
            if (i == 2u) say(o, "<p>夜深了，%s只有渡口的那一盏还亮着。</p>", lonely);
        }
    }
    say(o, "</body></html>");
}

static void le(uint8_t *p, uint32_t v, uint32_t n)
{
    for (uint32_t i = 0u; i < n; ++i) p[i] = (uint8_t)(v >> (8u * i));
}

static void zip_entry(out_t *o, const char *name, const char *data, size_t n)
{
    uint8_t h[30] = {0};
    le(h, 0x04034B50u, 4u);
    le(h + 4, 20u, 2u);
    le(h + 14, (uint32_t)crc32(0u, (const Bytef *)data, (uInt)n), 4u);
    le(h + 18, (uint32_t)n, 4u);
    le(h + 22, (uint32_t)n, 4u);
    le(h + 26, (uint32_t)strlen(name), 2u);
    put(o, h, sizeof(h));
    put(o, name, strlen(name));
    put(o, data, n);
}

static void tar_entry(out_t *o, const char *name, const char *data, size_t n)
{
    char h[512] = {0};
    uint32_t sum = 0u;
    (void)snprintf(h, 100u, "%s", name);
    (void)snprintf(h + 100, 8u, "%07o", 0644u);
    (void)snprintf(h + 124, 12u, "%011lo", (unsigned long)n);
    h[156] = '0';
    memcpy(h + 257, "ustar", 6u);
    memset(h + 148, ' ', 8u);
    for (size_t i = 0u; i < sizeof(h); ++i) sum += (uint8_t)h[i];
    (void)snprintf(h + 148, 8u, "%06o", sum);
    put(o, h, sizeof(h));
    put(o, data, n);
    memset(h, 0, sizeof(h));
    put(o, h, (512u - n % 512u) % 512u);
}

/* ---- Answers ---- */

static uint32_t param(const char *url, const char *name)
{
    const char *at = strstr(url, name);
    return at ? (uint32_t)strtoul(at + strlen(name), NULL, 10) : 0u;
}

/* As the server counts: UTF-16 units of the chapter as it came. */
static uint32_t units(const char *s, size_t n)
{
    uint32_t count = 0u;
    for (size_t i = 0u; i < n; ++i) {
        const uint8_t c = (uint8_t)s[i];
        count += (c & 0xC0u) == 0x80u ? 0u : c >= 0xF0u ? 2u : 1u;
    }
    return count;
}

static void range_of(const char *words, uint32_t *start, uint32_t *end)
{
    out_t html = {0};
    chapter_html(&html, 1001u, 1u);
    const char *at = strstr(html.p, words);
    *start = units(html.p, (size_t)(at - html.p));
    *end = *start + units(words, strlen(words));
    free(html.p);
}

static void shelf(out_t *o, bool more)
{
    say(o, "{\"books\":["
           "{\"bookId\":\"1001\",\"title\":\"渡口夜话\",\"author\":\"佚名\",\"format\":\"epub\",\"version\":11,\"chapterSize\":%u,\"soldout\":0},"
           "{\"bookId\":\"1002\",\"title\":\"The Ferry\",\"author\":\"Nobody\",\"format\":\"epub\",\"version\":12,\"chapterSize\":2,\"soldout\":0},"
           "{\"bookId\":\"1003\",\"title\":\"河边笔记\",\"author\":\"佚名\",\"format\":\"txt\",\"version\":13,\"chapterSize\":2,\"soldout\":0},"
           "{\"bookId\":\"1004\",\"title\":\"船只图册\",\"author\":\"佚名\",\"format\":\"pdf\",\"version\":14,\"chapterSize\":1,\"soldout\":0}"
           "],\"bookProgress\":["
           "{\"bookId\":\"1001\",\"progress\":30,\"chapterUid\":2,\"chapterIdx\":2,\"chapterOffset\":0,\"updateTime\":1735000500},"
           "{\"bookId\":\"1002\",\"progress\":10,\"chapterUid\":1,\"chapterIdx\":1,\"chapterOffset\":0,\"updateTime\":1735000400}]}", more ? 5u : 4u);
}

static void catalog(out_t *o, uint32_t book)
{
    static const char *const names[] = {"第一夜", "第二夜", "第三夜", "第四夜"};
    const uint32_t n = book == 1001u ? 4u : 2u;
    say(o, "{\"data\":[{\"bookId\":\"%u\",\"synckey\":5,\"updated\":[", book);
    for (uint32_t i = 0u; i < n; ++i) {
        say(o, "%s{\"chapterUid\":%u,\"chapterIdx\":%u,\"level\":1,\"wordCount\":1300,\"paid\":%u,\"title\":\"", i == 0u ? "" : ",",
            i + 1u, i + 1u, i == 3u ? 0u : 1u);
        if (book == 1002u) say(o, "Chapter %u", i + 1u);
        else say(o, "%s", names[i]);
        say(o, "\"}");
    }
    say(o, "]}]}");
}

static int chapter(out_t *o, const char *url)
{
    const uint32_t book = param(url, "bookId=");
    uint32_t uid = param(url, "chapterUid=");
    if (uid == 0u) uid = param(url, "chapters=");
    if (uid == 0u) uid = 1u;
    if (book == 1001u && uid == 4u) {
        say(o, "{\"errcode\":-2020,\"errmsg\":\"need pay\"}");
        return 402;
    }
    if (book == 1003u) {
        char name[32];
        static const char text[] = "河边的笔记。\r\n今天没有渡船，桥那边在修路。\r\n傍晚下了一点雨，很快又停了。\r\n";
        const char none[1024] = {0};
        (void)snprintf(name, sizeof(name), "1003_%u.txt", uid);
        tar_entry(o, name, text, sizeof(text) - 1u);
        put(o, none, sizeof(none));
        return 200;
    }
    out_t html = {0};
    chapter_html(&html, book, uid);
    zip_entry(o, "OEBPS/Text/ch.xhtml", html.p, html.len);
    free(html.p);
    return 200;
}

static void underlines(const pretend_weread_t *p, out_t *o, const char *url)
{
    uint32_t a[2], b[2];
    say(o, "{\"underlines\":[");
    if (param(url, "bookId=") == 1001u && param(url, "chapterUid=") == 1u) {
        range_of(quoted, &a[0], &b[0]);
        range_of(lonely, &a[1], &b[1]);
        const uint32_t off = p->moved ? 2u : 0u;
        if (!p->fewer) say(o, "{\"range\":\"%u-%u\",\"count\":2300},", a[0] + off, b[0] + off);
        say(o, "{\"range\":\"%u-%u\",\"count\":3},{\"range\":\"1-2\",\"count\":0}", a[1], b[1]);
    }
    say(o, "]}");
}

static void thoughts(const pretend_weread_t *p, out_t *o, const char *body)
{
    uint32_t a, b;
    const char *range = strstr(body, "\"range\":\""), *idx = strstr(body, "\"maxIdx\":");
    const uint32_t from = idx ? (uint32_t)strtoul(idx + 9, NULL, 10) : 0u;
    range_of(quoted, &a, &b);
    const uint32_t off = p->moved ? 2u : 0u;
    const bool many = range && strtoul(range + 9, NULL, 10) == a + off;
    if (!many) range_of(lonely, &a, &b);
    const uint32_t total = many ? 23u : 1u;
    say(o, "{\"reviews\":[{\"totalCount\":%u,\"hasMore\":%u,\"maxIdx\":%u,\"synckey\":77,\"pageReviews\":[", total,
        from + 20u < total ? 1u : 0u, from + 20u);
    for (uint32_t i = from; i < from + 20u && i < total; ++i) {
        const bool part = many && i == 0u;
        say(o, "%s{\"reviewId\":\"r_%u\",\"likesCount\":%u,\"commentsCount\":%u,\"review\":{\"userVid\":%u,\"createTime\":%u,"
               "\"range\":\"%u-%u\",\"abstract\":\"%s\",\"author\":{\"name\":\"读者%u\"},\"content\":\"", i == from ? "" : ",", i, 300u - i, i == 1u ? p->replies : 0u,
            i + 50u, 1735000000u - i * 86400u, part ? a + 8u : a + (many ? off : 0u), b + (many ? off : 0u),
            part ? &quoted[8u * 3u] : many ? quoted : lonely, i + 1u);
        if (i == 2u) { /* longer than a page */
            for (uint32_t k = 1u; k <= 30u; ++k) say(o, "%u，小时候外婆家也在河边，每天都要坐船去上学，冬天的雾很大，只听得见桨的声音。", k);
        } else {
            say(o, "第%u条想法：撑船的人其实一直在等。", i + 1u);
        }
        say(o, "\"}}");
    }
    say(o, "]}]}");
}

/* It does not say whether there are more. */
static void replies(const pretend_weread_t *p, out_t *o, const char *url)
{
    const uint32_t from = param(url, "commentsMaxIdx="), count = param(url, "commentsCount=");
    say(o, "{\"reviewId\":\"r_1\",\"review\":{\"content\":\"a\"},\"commentsCount\":%u,\"comments\":[", p->replies);
    for (uint32_t i = from; i < p->replies && i < from + count; ++i) {
        say(o, "%s{\"commentId\":\"c%u\",\"content\":\"%s\",\"createTime\":%u,\"author\":{\"name\":\"%s\"}%s}", i == from ? "" : ",", i,
            i == 0u ? "说得好。" : "我也这么想。", 1735000001u + i, i == 0u ? "读者甲" : "读者乙",
            i == 1u ? ",\"replyUser\":{\"name\":\"读者甲\"}" : "");
    }
    say(o, "]}");
}

static int answer(pretend_weread_t *p, const wr_http_req_t *req, out_t *o)
{
    const char *url = req->url;
    char body[1024];
    (void)snprintf(body, sizeof(body), "%.*s", (int)req->body_len, req->body ? (const char *)req->body : "");
    const bool refresh = strstr(url, "/login") && strstr(body, "refreshToken");
    if (p->garbage) {
        say(o, "{\"nonsense\":");
    } else if (strstr(url, "/wxticket")) {
        say(o, "{\"timeStamp\":\"1735000000\",\"signature\":\"s\",\"expires_in\":300}");
    } else if (strstr(url, "long.open.weixin.qq.com")) {
        const uint32_t n = p->polls++;
        say(o, "{\"wx_errcode\":%d,\"wx_code\":\"%s\"}", n < 2u ? 408 : n == 2u ? 404 : p->refuse ? 403 : 405, n > 2u ? "made_up" : "");
    } else if (strstr(url, "open.weixin.qq.com")) {
        out_t png = {0};
        make_code(&png);
        p->polls = 0u;
        say(o, "{\"errcode\":0,\"uuid\":\"made_up\",\"qrcode\":{\"qrcodebase64\":\"");
        put_base64(o, (const uint8_t *)png.p, png.len);
        say(o, "\"}}");
        free(png.p);
    } else if (strstr(url, "/login") && !(refresh && p->banned)) {
        ++p->asked[PRETEND_LOGIN];
        p->expired = false;
        say(o, "{\"vid\":42,\"accessToken\":\"made_up_%u\",\"refreshToken\":\"made_up\",\"name\":\"测试读者\"}", p->asked[PRETEND_LOGIN]);
    } else if (p->expired || refresh) {
        say(o, "{\"errcode\":-2012,\"errmsg\":\"expired\"}");
        return 401;
    } else if (strstr(url, "/shelf/syncbook")) {
        ++p->asked[PRETEND_SHELF];
        shelf(o, p->more);
    } else if (strstr(url, "/shelf/sync")) {
        say(o, "{\"synckey\":1,\"bookCount\":4,\"bookIds\":[{\"bookId\":\"1003\",\"type\":0},{\"bookId\":\"1002\",\"type\":0},"
               "{\"bookId\":\"1001\",\"type\":0},{\"bookId\":\"1004\",\"type\":0}]}");
    } else if (strstr(url, "/book/chapterInfos")) {
        ++p->asked[PRETEND_CATALOG];
        const char *id = strstr(body, "bookIds");
        catalog(o, id ? (uint32_t)strtoul(id + strcspn(id, "0123456789"), NULL, 10) : param(url, "bookId="));
    } else if (strstr(url, "/book/chapterdownload")) {
        ++p->asked[PRETEND_CHAPTER];
        return chapter(o, url);
    } else if (strstr(url, "/book/underlines")) {
        ++p->asked[PRETEND_UNDERLINES];
        underlines(p, o, url);
    } else if (strstr(url, "/book/readreviews")) {
        ++p->asked[PRETEND_THOUGHTS];
        thoughts(p, o, body);
    } else if (strstr(url, "/review/single")) {
        ++p->asked[PRETEND_REPLIES];
        replies(p, o, url);
    } else {
        return 404;
    }
    return 200;
}

static wr_err_t request(void *ctx, const wr_http_req_t *req, wr_http_on_header_cb on_header, wr_http_on_body_cb on_body,
                        void *cb_ctx, wr_http_resp_t *resp)
{
    (void)on_header;
    pretend_weread_t *p = (pretend_weread_t *)ctx;
    if (p->offline || atomic_load(&p->cancelled)) return WR_ERR_HTTP;
    out_t o = {0};
    resp->status_code = answer(p, req, &o);
    const bool on = o.len == 0u || on_body((const uint8_t *)o.p, o.len, cb_ctx);
    free(o.p);
    return on ? WR_OK : WR_ERR_ABORTED;
}

/* ---- The rest ---- */

static bool kv_get(void *ctx, const char *key, char *buf, size_t cap)
{
    const pretend_weread_t *p = (const pretend_weread_t *)ctx;
    for (size_t i = 0u; i < sizeof(p->kv) / sizeof(p->kv[0]); ++i) {
        if (p->kv[i].key[0] != '\0' && strcmp(p->kv[i].key, key) == 0) {
            return snprintf(buf, cap, "%s", p->kv[i].value) < (int)cap;
        }
    }
    return false;
}

static bool kv_del(void *ctx, const char *key)
{
    pretend_weread_t *p = (pretend_weread_t *)ctx;
    for (size_t i = 0u; i < sizeof(p->kv) / sizeof(p->kv[0]); ++i) {
        if (strcmp(p->kv[i].key, key) == 0) p->kv[i].key[0] = '\0';
    }
    return true;
}

static bool kv_set(void *ctx, const char *key, const char *value)
{
    pretend_weread_t *p = (pretend_weread_t *)ctx;
    (void)kv_del(ctx, key);
    for (size_t i = 0u; i < sizeof(p->kv) / sizeof(p->kv[0]); ++i) {
        if (p->kv[i].key[0] != '\0') continue;
        return snprintf(p->kv[i].key, sizeof(p->kv[i].key), "%s", key) < (int)sizeof(p->kv[i].key) &&
               snprintf(p->kv[i].value, sizeof(p->kv[i].value), "%s", value) < (int)sizeof(p->kv[i].value);
    }
    return false;
}

static int64_t now_ms(void *ctx)
{
    const pretend_weread_t *p = (const pretend_weread_t *)ctx;
    return p->now_ms != 0 ? p->now_ms : (int64_t)time(NULL) * 1000;
}

static void random_bytes(void *ctx, uint8_t *out, size_t n)
{
    (void)ctx;
    for (size_t i = 0u; i < n; ++i) out[i] = (uint8_t)(17u + 31u * i);
}

void pretend_weread_init(pretend_weread_t *p)
{
    memset(p, 0, sizeof(*p));
    p->replies = 2u;
    atomic_init(&p->cancelled, false);
}

wr_hal_t pretend_weread_net(pretend_weread_t *p)
{
    return (wr_hal_t){
        .ctx = p, .http_request = request, .kv_get = kv_get, .kv_set = kv_set, .kv_del = kv_del, .now_ms = now_ms,
        .random_bytes = random_bytes
    };
}

void pretend_weread_cancel(void *p, bool on) { atomic_store(&((pretend_weread_t *)p)->cancelled, on); }
