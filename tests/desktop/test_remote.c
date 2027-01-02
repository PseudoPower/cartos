/* A book of another module: chapters that are missing and then come, its own place
 * and marks, and what others have marked. */
#include "book_card.h"

/* ---- The other module: the chapters of a whole book, one by one ---- */

#define COUNT 12u
static struct {
    uint32_t         here; /* bit k: chapter k is there */
    uint32_t         owner, rev, open, size, crc, marks;
    cart_book_mark_t mark[3];
    uint32_t         of;   /* the chapter they are in */
    cart_err_t       err;  /* of part(), instead of an answer */
    uint32_t         begin;
    uint64_t         at[COUNT];
    uint32_t         bytes[COUNT];
} other;

static cart_err_t o_open(void *ctx, uint32_t app_gen, const char *name, size_t len, cart_book_t *info, void **book)
{
    if (other.owner != 0u && app_gen != other.owner) return CART_ERR_DENIED;
    if (len != 3u || memcmp(name, "one", 3u) != 0) return CART_ERR_NOT_FOUND;
    *info = (cart_book_t){.id = "test:one:1", .chapters = COUNT, .chapter = other.begin};
    *book = ctx;
    ++other.open;
    return CART_OK;
}
static void o_close(void *ctx, void *book)
{
    assert(book == ctx && other.open != 0u);
    --other.open;
}
static void o_chapter(void *ctx, void *book, uint32_t i, cart_book_chapter_t *out)
{
    assert(book == ctx && i < COUNT);
    *out = (cart_book_chapter_t){.uid = 100u + i, .size = i == 5u ? 60000u : 2000u, .level = (uint16_t)(i % 2u),
                                 .there = (other.here >> i & 1u) != 0u};
    (void)snprintf(out->title, sizeof(out->title), "chapter %u", i);
}
static cart_err_t o_part(void *ctx, void *book, uint32_t i, cart_book_part_t *out)
{
    assert(book == ctx && i < COUNT);
    if (other.err != CART_OK) return other.err;
    if ((other.here >> i & 1u) == 0u) return CART_ERR_NOT_FOUND;
    *out = (cart_book_part_t){.path = "whole.ikb", .offset = other.at[i], .size = other.bytes[i]};
    return CART_OK;
}
static uint32_t o_marks(void *ctx, void *book, uint32_t i, uint32_t size, uint32_t crc, cart_book_mark_t *out, uint32_t cap)
{
    assert(book == ctx && size != 0u);
    other.size = size;
    other.crc = crc;
    const uint32_t n = i == other.of ? other.marks : 0u;
    for (uint32_t k = 0u; k < n && n <= cap; ++k) out[k] = other.mark[k];
    return n;
}
static uint32_t o_rev(void *ctx, void *book)
{
    assert(book == ctx);
    return other.rev;
}

static FILE *whole;
static ikb_err_t w_read(void *ctx, uint64_t at, void *dst, size_t n)
{
    (void)ctx;
    return fseek(whole, (long)at, SEEK_SET) == 0 && fread(dst, 1u, n, whole) == n ? IKB_OK : IKB_ERR_IO;
}
static ikb_err_t w_size(void *ctx, uint64_t *out)
{
    (void)ctx;
    assert(fseek(whole, 0, SEEK_END) == 0);
    *out = (uint64_t)ftell(whole);
    return IKB_OK;
}

static void take_apart(void)
{
    static uint8_t data[1024u * 1024u];
    FILE *f = fopen(BOOK, "rb");
    assert(f);
    const size_t n = fread(data, 1u, sizeof(data), f);
    assert(n != 0u && n < sizeof(data) && fclose(f) == 0);
    put("whole.ikb", data, n);
    whole = fopen(BOOK, "rb");
    ikb_reader_t r;
    ikb_limits_t limits;
    ikb_limits_default(&limits);
    const ikb_io_t io = {.read_at = w_read, .get_size = w_size};
    assert(whole && ikb_open(&r, &io, &limits) == IKB_OK && r.hdr.chapter_count == COUNT);
    for (uint32_t i = 0u; i < COUNT; ++i) {
        ikb_chapter_entry_t e;
        assert(ikb_get_chapter_entry(&r, i, &e) == IKB_OK);
        other.at[i] = e.offset;
        other.bytes[i] = e.size;
    }
    assert(fclose(whole) == 0);
}

static cart_err_t go(cart_handle_t doc, uint32_t chapter, uint32_t offset) { return page(doc, chapter, offset).err; }

static cart_reader_loc_t where(cart_handle_t doc, uint16_t op, uint32_t *parts)
{
    uint8_t req[4], resp[12];
    size_t len = sizeof(resp);
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, doc);
    assert(drv_call(op, req, w.len, resp, &len) == CART_OK);
    cart_rd_t r = cart_rd_init(resp, len);
    const cart_reader_loc_t at = cart_reader_loc_decode(&r);
    if (parts) *parts = cart_rd_u32(&r);
    return at;
}

/* ---- Tests ---- */

static void test_missing(void)
{
    other.here = 1u << 1;
    boot(true);
    cart_handle_t doc = CART_HANDLE_INVALID;
    assert(try_open("weread:two", &doc) == CART_ERR_NOT_FOUND);
    assert(try_open("one", &doc) == CART_ERR_NOT_FOUND); /* a file */
    other.owner = 12345u;
    assert(try_open("weread:one", &doc) == CART_ERR_DENIED);
    other.owner = 0u;
    other.begin = 1u;
    doc = open_book("weread:one");
    assert(drv_result(0u)->len == 8u && le(drv_result(0u)->payload, 4u) == COUNT && le(drv_result(0u)->payload + 4, 4u) == COUNT);
    assert(where(doc, CART_READER_OP_GET_PLACE, NULL).chapter == 1u);

    assert(go(doc, 0u, 0u) == CART_ERR_NOT_FOUND);
    const shown_t one = page(doc, 1u, 0u);
    assert(one.err == CART_OK && one.dark != 0u && one.at.prev.chapter == 0u && (one.at.flags & CART_READER_PAGE_FIRST) == 0u);
    assert(go(doc, 0u, UINT32_MAX) == CART_ERR_NOT_FOUND && go(doc, 2u, 0u) == CART_ERR_NOT_FOUND);
    assert(page(doc, 1u, 0u).look == one.look); /* the page before is still there */
    other.here |= 1u << 0 | 1u << 2;
    assert(go(doc, 2u, 0u) == CART_OK && go(doc, 0u, UINT32_MAX) == CART_OK);
    other.err = CART_ERR_IO;
    assert(go(doc, 3u, 0u) == CART_ERR_IO);
    other.err = CART_OK;

    uint32_t parts;
    assert(go(doc, 2u, 0u) == CART_OK);
    (void)where(doc, CART_READER_OP_GET_PROGRESS, &parts);
    assert(parts == 2u * 2000u * CART_READER_PARTS / (11u * 2000u + 60000u));
    drv_drop(doc);
    finish();
    assert(other.open == 0u);

    /* Its place is kept, and wins over that of the module. */
    boot(true);
    doc = open_book("weread:one");
    const cart_reader_loc_t at = where(doc, CART_READER_OP_GET_PLACE, NULL);
    const shown_t again = render(doc, at);
    assert(again.err == CART_OK && again.at.start.chapter == 2u);
    finish();
    clear_shelf();
    assert(other.open == 0u);
}

static void test_toc(void)
{
    other.here = 1u << 3;
    boot(false);
    const cart_handle_t doc = open_book("weread:one");
    uint8_t req[CART_READER_TOC_REQ_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_toc_req_encode(&w, &(cart_reader_toc_req_t){.doc = doc, .offset = 2u, .limit = 3u});
    assert(drv_start(5u, CART_READER_OP_GET_TOC, req, w.len) == CART_OK);
    wait_for(5u);
    const drv_result_t *r = drv_result(5u);
    cart_reader_toc_head_t h;
    assert(r->err == CART_OK && cart_reader_toc_head_decode(r->payload, r->len, &h));
    assert(h.count == 3u && h.next_offset == 5u && !h.end);
    const cart_blob_desc_t *b = (const cart_blob_desc_t *)cart_handle_get(env.host, r->handle, CART_TYPE_BLOB);
    cart_rd_t rd = cart_rd_init(b->data, b->len);
    for (uint32_t i = 2u; i < 5u; ++i) {
        cart_reader_toc_t e;
        char want[32];
        (void)snprintf(want, sizeof(want), "chapter %u", i);
        assert(cart_reader_toc_decode(&rd, &e) && e.at.chapter == i && strcmp(e.title, want) == 0);
        assert(e.state == (i == 3u ? CART_READER_CHAPTER_READY : CART_READER_CHAPTER_PENDING) && e.level == i % 2u);
    }
    finish();
}

static void test_marks(void)
{
    other.here = 0xFFFu;
    other.of = 1u;
    boot(true);
    const cart_handle_t doc = open_book("weread:one");
    const shown_t plain = page(doc, 1u, 0u);
    assert(plain.err == CART_OK && other.size != 0u && other.crc != 0u);
    /* A long one, and a short one in it */
    const cart_reader_selection_t first = pick(doc, CART_READER_SELECT_WORD, 60, 200);
    (void)pick(doc, CART_READER_SELECT_CLEAR, 0, 0);
    assert(first.length != 0u);
    other.mark[0] = (cart_book_mark_t){first.at.offset - 30u, 120u, 7u};
    other.mark[1] = (cart_book_mark_t){first.at.offset, first.length, 9u};
    other.marks = 2u;
    assert(page(doc, 1u, 0u).look == plain.look); /* nobody has said that there is news */
    ++other.rev;
    const shown_t dotted = page(doc, 1u, 0u);
    assert(dotted.look != plain.look && dotted.dark > plain.dark);
    assert((plain.at.flags & CART_READER_PAGE_MARKS) == 0u && (dotted.at.flags & CART_READER_PAGE_MARKS) != 0u);
    cart_reader_selection_t s = pick(doc, CART_READER_SELECT_LOOK, 60, 200);
    assert(s.flags == CART_READER_SELECTION_OTHERS && s.mark == 9u && s.at.offset == first.at.offset && s.length == first.length);
    assert(s.bottom > s.top);
    s = pick(doc, CART_READER_SELECT_LOOK, 130, 200);
    assert(s.flags == CART_READER_SELECTION_OTHERS && s.mark == 7u);

    /* One's own comes first. */
    (void)pick(doc, CART_READER_SELECT_WORD, 60, 200);
    uint8_t req[CART_READER_MARK_HEAD_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_mark_req_encode(&w, &(cart_reader_mark_req_t){.doc = doc, .note_len = CART_READER_KEEP});
    assert(drv_start(4u, CART_READER_OP_MARK, req, w.len) == CART_OK);
    wait_for(4u);
    assert(drv_result(4u)->err == CART_OK && page(doc, 1u, 0u).look != dotted.look);
    s = pick(doc, CART_READER_SELECT_LOOK, 60, 200);
    assert(s.flags == 0u && s.mark == 1u);

    assert(page(doc, 2u, 0u).err == CART_OK); /* none there */
    s = pick(doc, CART_READER_SELECT_LOOK, 60, 200);
    assert(s.flags == 0u && s.mark == 0u);
    finish();
    clear_shelf();

    /* Without memory the page is there all the same. */
    for (uint32_t at = 1u; at < 60u; ++at) {
        boot(false);
        cart_handle_t d = CART_HANDLE_INVALID;
        heap_fail = at;
        if (try_open("weread:one", &d) == CART_OK) (void)page(d, 1u, 0u);
        heap_fail = 0u;
        if (d != CART_HANDLE_INVALID) assert(page(d, 2u, 0u).err == CART_OK);
        finish();
        assert(other.open == 0u);
    }
}

int main(void)
{
    strcpy(root, "/tmp/cartos-remote.XXXXXX");
    assert(mkdtemp(root));
    books_of_others = (cart_book_api_t){&other, o_open, o_close, o_chapter, o_part, o_marks, o_rev};
    take_apart();
    test_missing();
    test_toc();
    test_marks();
    each_file("", unlink_it, NULL);
    assert(rmdir(root) == 0);
    return 0;
}
