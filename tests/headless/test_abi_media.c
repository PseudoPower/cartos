/* audio v1 and reader v1 on the wire. */
#include "cart_audio_v1.h"
#include "cart_reader_v1.h"
#include "golden.h"

static uint8_t   buf[CART_READER_MARK_SIZE];
static cart_wr_t fresh(void) { return cart_wr_init(buf, sizeof(buf)); }

/* ---- audio ---- */

static bool play_ok(const uint8_t *b, size_t n)
{
    const uint8_t *uri;
    uint16_t len;
    return cart_audio_play_decode(b, n, &uri, &len) && len == 5u && memcmp(uri, "a.mp3", 5u) == 0;
}

static bool volume_ok(const uint8_t *b, size_t n)
{
    uint8_t v;
    return cart_audio_volume_decode(b, n, &v) && v == 100u;
}

static bool state_ok(const uint8_t *b, size_t n)
{
    cart_audio_state_t s;
    return cart_audio_state_decode(b, n, &s) && s.track == 2u && s.position_ms == 1000u &&
           s.duration_ms == 65536u && s.error == CART_ERR_IO && s.status == CART_AUDIO_ERROR &&
           s.volume == 30u;
}

static void test_audio(void)
{
    static const uint8_t play[] = {5, 0, 0, 0, 'a', '.', 'm', 'p', '3'};
    cart_wr_t w = fresh();
    cart_audio_play_encode(&w, "a.mp3", 5u);
    GOLDEN_ENCODED(w, play);
    golden_cuts(play, sizeof(play), play_ok);
    golden_poke(play, sizeof(play), 2u, 1u, play_ok);
    golden_poke(play, sizeof(play), 4u, 0u, play_ok);
    golden_poke(play, sizeof(play), 8u, 0xE5u, play_ok);
    w = fresh();
    cart_audio_play_encode(&w, "", 0u);
    assert(w.bad);

    static const uint8_t volume[] = {100, 0, 0, 0};
    w = fresh();
    cart_audio_volume_encode(&w, 100u);
    GOLDEN_ENCODED(w, volume);
    golden_cuts(volume, sizeof(volume), volume_ok);
    golden_poke(volume, sizeof(volume), 0u, 101u, volume_ok);
    golden_poke(volume, sizeof(volume), 3u, 1u, volume_ok);

    static const uint8_t state[] = {
        2, 0, 0, 0, 0xE8, 3, 0, 0, 0, 0, 1, 0, 0xF9, 0xFF, 0xFF, 0xFF, 5, 30, 1, 2
    };
    const cart_audio_state_t s = {2u, 1000u, 65536u, CART_ERR_IO, CART_AUDIO_ERROR, 30u, 0x0201u};
    w = fresh();
    cart_audio_state_encode(&w, &s);
    GOLDEN_ENCODED(w, state);
    golden_cuts(state, sizeof(state), state_ok);
    golden_poke(state, sizeof(state), 16u, 2u, state_ok);  /* error outside ERROR */
    golden_poke(state, sizeof(state), 12u, 1u, state_ok);  /* positive error in ERROR */
    golden_poke(state, sizeof(state), 16u, 6u, state_ok);  /* unknown status */
    golden_poke(state, sizeof(state), 17u, 101u, state_ok);

    cart_event_t ev = cart_audio_event_encode(CART_AUDIO_EV_PROGRESS, &s, 4u);
    cart_audio_event_kind_t kind;
    cart_audio_state_t back;
    assert(ev.type == CART_EV_SERVICE && ev.target_app_gen == CART_APP_GEN_SYSTEM);
    assert(ev.coalesce_key != 0u && ev.payload_len == CART_AUDIO_STATE_SIZE);
    assert(cart_audio_event_decode(&ev, 4u, &kind, &back) && kind == CART_AUDIO_EV_PROGRESS);
    assert(!cart_audio_event_decode(&ev, 5u, &kind, &back));
    ev.arg0 = 3u;
    assert(!cart_audio_event_decode(&ev, 4u, &kind, &back));
    assert(cart_audio_event_encode(CART_AUDIO_EV_STATE, &s, 4u).coalesce_key == 0u);
}

/* ---- reader ---- */

static bool uri_ok(const uint8_t *b, size_t n)
{
    cart_reader_source_t s;
    return cart_reader_source_decode(b, n, &s) && s.kind == CART_READER_SOURCE_URI &&
           s.uri_len == 2u && memcmp(s.uri, "/b", 2u) == 0;
}

static bool blob_ok(const uint8_t *b, size_t n)
{
    cart_reader_source_t s;
    return cart_reader_source_decode(b, n, &s) && s.kind == CART_READER_SOURCE_BLOB &&
           s.blob == 0x10002u;
}

static bool render_ok(const uint8_t *b, size_t n)
{
    cart_reader_render_t q;
    return cart_reader_render_decode(b, n, &q) && q.doc == 0x10003u && q.at.chapter == 1u &&
           q.at.offset == 200u && q.width == 480u && q.height == 800u && q.format == CART_PIX_I4 &&
           q.hint == CART_REFRESH_FAST;
}

static bool page_ok(const uint8_t *b, size_t n)
{
    cart_reader_page_t p;
    return cart_reader_page_decode(b, n, &p) && p.start.chapter == 1u && p.prev.offset == 200u &&
           p.next.offset == 100u && p.flags == CART_READER_PAGE_LAST;
}

static bool toc_req_ok(const uint8_t *b, size_t n)
{
    cart_reader_toc_req_t q;
    return cart_reader_toc_req_decode(b, n, &q) && q.doc == 1u && q.offset == 2u && q.limit == 3u;
}

static bool toc_head_ok(const uint8_t *b, size_t n)
{
    cart_reader_toc_head_t h;
    return cart_reader_toc_head_decode(b, n, &h) && h.next_offset == 5u && h.count == 3u && h.end;
}

static bool toc_ok(const uint8_t *b, size_t n)
{
    cart_rd_t r = cart_rd_init(b, n);
    cart_reader_toc_t t;
    return cart_reader_toc_decode(&r, &t) && cart_rd_done(&r) && t.at.chapter == 1u &&
           t.at.offset == 2u && t.level == 1u && strcmp(t.title, "章") == 0;
}

static bool style_ok(const uint8_t *b, size_t n)
{
    cart_handle_t doc;
    cart_reader_style_t s;
    return cart_reader_style_decode(b, n, &doc, &s) && doc == 1u && s.font_px == 24u &&
           s.line_percent == 150u && s.margin_x == 16u && s.margin_y == 20u && s.justify;
}

static bool taps_ok(const uint8_t *b, size_t n)
{
    uint8_t out[CART_READER_TAPS];
    return cart_reader_taps_decode(b, n, out);
}

static bool pair_ok(const uint8_t *b, size_t n)
{
    uint32_t x, y;
    return cart_reader_pair_decode(b, n, &x, &y) && x == 1u && y == 258u;
}

static bool select_ok(const uint8_t *b, size_t n)
{
    cart_handle_t doc;
    cart_reader_select_t how;
    int16_t x, y;
    return cart_reader_select_decode(b, n, &doc, &how, &x, &y) && doc == 1u && how == CART_READER_SELECT_GRAB &&
           x == -2 && y == 300;
}

static bool selection_ok(const uint8_t *b, size_t n)
{
    cart_reader_selection_t s;
    return cart_reader_selection_decode(b, n, &s) && s.at.chapter == 1u && s.at.offset == 2u && s.length == 3u &&
           s.mark == 4u && s.style == CART_READER_REVERSE && s.top == 5u && s.bottom == 6u;
}

static bool mark_req_ok(const uint8_t *b, size_t n)
{
    cart_reader_mark_req_t q;
    return cart_reader_mark_req_decode(b, n, &q) && q.doc == 1u && q.mark == 2u && q.style == CART_READER_WAVE &&
           q.note_len == 3u && memcmp(q.note, "章", 3u) == 0;
}

static bool marks_head_ok(const uint8_t *b, size_t n)
{
    cart_reader_marks_head_t h;
    return cart_reader_marks_head_decode(b, n, &h) && h.next_offset == 5u && h.count == 3u && h.end && h.total == 5u;
}

static bool mark_ok(const uint8_t *b, size_t n)
{
    cart_rd_t r = cart_rd_init(b, n);
    cart_reader_mark_t m;
    return cart_reader_mark_decode(&r, &m) && cart_rd_done(&r) && m.at.chapter == 1u && m.at.offset == 2u &&
           m.length == 3u && m.mark == 4u && m.style == CART_READER_REVERSE &&
           m.flags == (CART_READER_MARK_NOTE | CART_READER_MARK_LOST) && strcmp(m.text, "章") == 0 &&
           strcmp(m.note, "b") == 0;
}

static bool lookup_ok(const uint8_t *b, size_t n)
{
    cart_reader_lookup_t q;
    return cart_reader_lookup_decode(b, n, &q) && q.doc == 1u && q.at.chapter == 2u && q.at.offset == 3u &&
           q.length == 4u && q.index == 1u && q.state == 2u;
}
static bool word_ok(const uint8_t *b, size_t n)
{
    cart_reader_word_t h;
    return cart_reader_word_decode(b, n, &h) && h.state == 3u && h.index == 1u && h.count == 2u && h.names_len == 5u &&
           h.word_len == 1u && h.phonetic_len == 2u && h.meaning_len == 3u && h.definition_len == 4u;
}

static void test_words(void)
{
    static const uint8_t lookup[] = {1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4, 0, 0, 0, 1, 0, 2, 0};
    cart_wr_t w = fresh();
    cart_reader_lookup_encode(&w, &(cart_reader_lookup_t){1u, {2u, 3u}, 4u, 1u, 2u});
    GOLDEN_ENCODED(w, lookup);
    golden_cuts(lookup, sizeof(lookup), lookup_ok);
    golden_poke(lookup, sizeof(lookup), 12u, 0u, lookup_ok);
    golden_poke(lookup, sizeof(lookup), 16u, 4u, lookup_ok);
    golden_poke(lookup, sizeof(lookup), 18u, 3u, lookup_ok);

    static const uint8_t word[] = {3, 0, 1, 0, 2, 0, 5, 0, 1, 0, 2, 0, 3, 0, 4, 0};
    w = fresh();
    cart_reader_word_encode(&w, &(cart_reader_word_t){3u, 1u, 2u, 5u, 1u, 2u, 3u, 4u});
    GOLDEN_ENCODED(w, word);
    golden_cuts(word, sizeof(word), word_ok);
    golden_poke(word, sizeof(word), 0u, 4u, word_ok);
    golden_poke(word, sizeof(word), 2u, 2u, word_ok);
    golden_poke(word, sizeof(word), 4u, 5u, word_ok);
    golden_poke(word, sizeof(word), 13u, 4u, word_ok);
}

static void test_marks(void)
{
    static const uint8_t select[] = {1, 0, 0, 0, 4, 0, 0, 0, 0xFE, 0xFF, 0x2C, 1};
    cart_wr_t w = fresh();
    cart_reader_select_encode(&w, 1u, CART_READER_SELECT_GRAB, -2, 300);
    GOLDEN_ENCODED(w, select);
    golden_cuts(select, sizeof(select), select_ok);
    golden_poke(select, sizeof(select), 4u, 5u, select_ok);
    golden_poke(select, sizeof(select), 6u, 1u, select_ok);

    static const uint8_t selection[] = {1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4, 0, 0, 0, 3, 0, 5, 0, 6, 0, 1, 0};
    w = fresh();
    cart_reader_selection_encode(&w, &(cart_reader_selection_t){{1u, 2u}, 3u, 4u, CART_READER_REVERSE, 5u, 6u, 1u});
    GOLDEN_ENCODED(w, selection);
    golden_cuts(selection, sizeof(selection), selection_ok);

    static const uint8_t req[] = {1, 0, 0, 0, 2, 0, 0, 0, 2, 0, 3, 0, 0xE7, 0xAB, 0xA0};
    w = fresh();
    cart_reader_mark_req_encode(&w, &(cart_reader_mark_req_t){1u, 2u, CART_READER_WAVE, 3u, (const uint8_t *)"章"});
    GOLDEN_ENCODED(w, req);
    golden_cuts(req, sizeof(req), mark_req_ok);
    golden_poke(req, sizeof(req), 8u, 4u, mark_req_ok);
    golden_poke(req, sizeof(req), 12u, 0xFFu, mark_req_ok);
    /* A new mark must say what it looks like. */
    w = fresh();
    cart_reader_mark_req_encode(&w, &(cart_reader_mark_req_t){.doc = 1u, .style = CART_READER_KEEP});
    assert(w.bad);

    static const uint8_t head[] = {5, 0, 0, 0, 3, 0, 1, 0, 5, 0, 0, 0};
    w = fresh();
    cart_reader_marks_head_encode(&w, &(cart_reader_marks_head_t){5u, 3u, true, 5u});
    GOLDEN_ENCODED(w, head);
    golden_cuts(head, sizeof(head), marks_head_ok);
    golden_poke(head, sizeof(head), 6u, 2u, marks_head_ok);

    static const uint8_t mark[CART_READER_MARK_SIZE] = {
        1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4, 0, 0, 0, 3, 0, 6, 0, 0xE7, 0xAB, 0xA0, [116] = 'b'
    };
    w = fresh();
    cart_reader_mark_encode(&w, &(cart_reader_mark_t){
        {1u, 2u}, 3u, 4u, CART_READER_REVERSE, CART_READER_MARK_NOTE | CART_READER_MARK_LOST, "章", "b"});
    GOLDEN_ENCODED(w, mark);
    golden_cuts(mark, sizeof(mark), mark_ok);
    golden_poke(mark, sizeof(mark), 12u, 0u, mark_ok);
    golden_poke(mark, sizeof(mark), 16u, 4u, mark_ok);
    golden_poke(mark, sizeof(mark), 18u, 14u, mark_ok);
    golden_poke(mark, sizeof(mark), 20u, 0xFFu, mark_ok);
}

static void test_reader(void)
{
    static const uint8_t uri[] = {1, 0, 2, 0, 0, 0, 0, 0, '/', 'b'};
    cart_wr_t w = fresh();
    cart_reader_source_encode(&w, &(cart_reader_source_t){
        .kind = CART_READER_SOURCE_URI, .uri = (const uint8_t *)"/b", .uri_len = 2u});
    GOLDEN_ENCODED(w, uri);
    golden_cuts(uri, sizeof(uri), uri_ok);
    golden_poke(uri, sizeof(uri), 0u, 3u, uri_ok);
    golden_poke(uri, sizeof(uri), 4u, 1u, uri_ok); /* both sources at once */
    golden_poke(uri, sizeof(uri), 9u, 0u, uri_ok);

    static const uint8_t blob[] = {2, 0, 0, 0, 2, 0, 1, 0};
    w = fresh();
    cart_reader_source_encode(&w, &(cart_reader_source_t){
        .kind = CART_READER_SOURCE_BLOB, .blob = 0x10002u});
    GOLDEN_ENCODED(w, blob);
    golden_cuts(blob, sizeof(blob), blob_ok);
    w = fresh();
    cart_reader_source_encode(&w, &(cart_reader_source_t){.kind = CART_READER_SOURCE_BLOB});
    assert(w.bad);

    static const uint8_t render[] = {
        3, 0, 1, 0, 1, 0, 0, 0, 200, 0, 0, 0, 0xE0, 1, 0x20, 3, 2, 1, 0, 0
    };
    w = fresh();
    cart_reader_render_encode(&w, &(cart_reader_render_t){
        0x10003u, {1u, 200u}, 480u, 800u, CART_PIX_I4, CART_REFRESH_FAST});
    GOLDEN_ENCODED(w, render);
    golden_cuts(render, sizeof(render), render_ok);
    golden_poke(render, sizeof(render), 16u, 0u, render_ok);
    golden_poke(render, sizeof(render), 16u, 6u, render_ok);
    golden_poke(render, sizeof(render), 17u, 4u, render_ok);
    golden_poke(render, sizeof(render), 19u, 1u, render_ok);

    static const uint8_t page[] = {
        1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 200, 0, 0, 0, 1, 0, 0, 0, 100, 0, 0, 0, 2, 0, 0, 0
    };
    w = fresh();
    cart_reader_page_encode(&w, &(cart_reader_page_t){
        {1u, 0u}, {0u, 200u}, {1u, 100u}, CART_READER_PAGE_LAST});
    GOLDEN_ENCODED(w, page);
    golden_cuts(page, sizeof(page), page_ok);
    golden_poke(page, sizeof(page), 24u, 16u, page_ok);

    static const uint8_t toc_req[] = {1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0};
    w = fresh();
    cart_reader_toc_req_encode(&w, &(cart_reader_toc_req_t){1u, 2u, 3u});
    GOLDEN_ENCODED(w, toc_req);
    golden_cuts(toc_req, sizeof(toc_req), toc_req_ok);
    golden_poke(toc_req, sizeof(toc_req), 8u, 0u, toc_req_ok);
    golden_poke(toc_req, sizeof(toc_req), 10u, 1u, toc_req_ok);

    static const uint8_t toc_head[] = {5, 0, 0, 0, 3, 0, 1, 0};
    w = fresh();
    cart_reader_toc_head_encode(&w, &(cart_reader_toc_head_t){5u, 3u, true});
    GOLDEN_ENCODED(w, toc_head);
    golden_cuts(toc_head, sizeof(toc_head), toc_head_ok);
    golden_poke(toc_head, sizeof(toc_head), 6u, 3u, toc_head_ok);

    static const uint8_t toc[CART_READER_TOC_SIZE] = {
        1, 0, 0, 0, 2, 0, 0, 0, 1, 0, 2, 0, 0xE7, 0xAB, 0xA0
    };
    w = fresh();
    cart_reader_toc_encode(&w, &(cart_reader_toc_t){{1u, 2u}, 1u, CART_READER_CHAPTER_FAILED, "章"});
    GOLDEN_ENCODED(w, toc);
    golden_cuts(toc, sizeof(toc), toc_ok);
    golden_poke(toc, sizeof(toc), 10u, 3u, toc_ok);
    golden_poke(toc, sizeof(toc), 12u, 0xFFu, toc_ok);
    golden_poke(toc, sizeof(toc), sizeof(toc) - 1u, 1u, toc_ok);

    static const uint8_t style[] = {1, 0, 0, 0, 24, 0, 150, 0, 16, 0, 20, 0, 1, 14, 0xA0, 0x0F};
    w = fresh();
    cart_reader_style_encode(&w, 1u, &(cart_reader_style_t){24u, 150u, 16u, 20u, true, 4000u, CART_READER_GAP_WIDE, true, true});
    GOLDEN_ENCODED(w, style);
    golden_cuts(style, sizeof(style), style_ok);
    golden_poke(style, sizeof(style), 4u, 7u, style_ok);
    golden_poke(style, sizeof(style), 6u, 99u, style_ok);
    golden_poke(style, sizeof(style), 12u, 2u, style_ok);
    golden_poke(style, sizeof(style), 13u, 16u, style_ok);

    static const uint8_t taps[] = {4, 0, 5, 64, 2, 67, 1, 66, 65, 0, 0, 0};
    w = fresh();
    cart_reader_taps_encode(&w, taps);
    GOLDEN_ENCODED(w, taps);
    golden_cuts(taps, sizeof(taps), taps_ok);
    golden_poke(taps, sizeof(taps), 0u, 3u, taps_ok);
    golden_poke(taps, sizeof(taps), 0u, 68u, taps_ok);
    golden_poke(taps, sizeof(taps), 4u, 4u, taps_ok); /* no way to the menu */
    golden_poke(taps, sizeof(taps), 9u, 1u, taps_ok);

    static const uint8_t pair[] = {1, 0, 0, 0, 2, 1, 0, 0};
    w = fresh();
    cart_reader_pair_encode(&w, 1u, 258u);
    GOLDEN_ENCODED(w, pair);
    golden_cuts(pair, sizeof(pair), pair_ok);
}

int main(void)
{
    test_audio();
    test_reader();
    test_marks();
    test_words();
    return 0;
}
