/* A dictionary on the card: words looked up, short meanings above them, and the
 * words a person knows, kept in a file as InkBook has it. */
#include "book_card.h"

#include "ikb/ikb_codec.h"

enum { LOOK = 4u, KNOW = 5u };

/* ---- A small dictionary ---- */

static uint8_t dict[16u * 1024u];
static size_t  dict_len;

typedef struct {
    const char *word;
    uint32_t    rank, flags;
    const char *gloss;
} common_t;
static const common_t commons[] = {
    {"good", 200u, 0u, "好的"},   {"half", 300u, 0u, ""},     {"one", 50u, 0u, "一"},
    {"quote", 4500u, 0u, "引用"}, {"second", 9000u, 1u, "二"}, {"side", 9000u, 1u, "某人"},
    {"three", 5000u, 0u, "三个"}, {"two", 9000u, 0u, "二"},
};
static const struct { const char *form; uint32_t base; } forms[] = {{"best", 0u}, {"quoted", 3u}, {"two", 2u}};
/* Word, as written, phonetic, meaning, definition; in two blocks */
static const char *const entries[][5] = {
    {"good", "good", "gud", "a. 好的", "a. having desirable qualities"},
    {"one", "one", "wʌn", "num. 一", NULL},
    {"right side", NULL, NULL, "右边", NULL},
    {"three", "three", "θri:", "num. 三", "n. the cardinal number"},
    {"three", "Three", NULL, "三号", NULL},
};
#define SPLIT 3u /* the first of the second block */

static void add(const void *p, size_t n)
{
    assert(dict_len + n <= sizeof(dict));
    memcpy(dict + dict_len, p, n);
    dict_len += n;
}
static void add32(uint32_t v)
{
    uint8_t b[4];
    set32(b, v);
    add(b, 4u);
}
static void add16(uint32_t v) { add(&(uint8_t[]){(uint8_t)v, (uint8_t)(v >> 8)}, 2u); }
static void field(uint32_t tag, const char *s)
{
    if (!s) return;
    add16(tag);
    add16((uint32_t)strlen(s));
    add(s, strlen(s));
}

static size_t begin(uint32_t i)
{
    while (dict_len % 4u != 0u) add("", 1u);
    set32(dict + 28u + 12u * i, (uint32_t)dict_len);
    return dict_len;
}
static void end(uint32_t i, size_t at)
{
    set32(dict + 32u + 12u * i, (uint32_t)(dict_len - at));
    if (i < 4u) set32(dict + 36u + 12u * i, crc32_of(dict + at, dict_len - at));
}

static void seal(void)
{
    set32(dict + 8, (uint32_t)dict_len);
    set32(dict + 92, crc32_of(dict, 92u));
}

static size_t part_of(uint32_t i) { return le(dict + 28u + 12u * i, 4u); }

static void make_dict(const char *to)
{
    const uint32_t nc = sizeof(commons) / sizeof(commons[0]), nf = sizeof(forms) / sizeof(forms[0]);
    memset(dict, 0, sizeof(dict));
    dict_len = 96u;
    memcpy(dict, "IKD1\1\0\0\0", 8u);
    set32(dict + 12, 5u);
    set32(dict + 16, nc);
    set32(dict + 20, nf);
    set32(dict + 24, 2u);
    size_t at = begin(0u);
    field(1u, "test");
    field(2u, "en");
    field(3u, to);
    end(0u, at);

    at = begin(1u);
    uint32_t text = nc * 12u;
    for (uint32_t i = 0u; i < nc; ++i) {
        add32(text);
        add32(commons[i].rank);
        add(&(uint8_t[]){(uint8_t)strlen(commons[i].word), (uint8_t)commons[i].flags}, 2u);
        add16((uint32_t)strlen(commons[i].gloss));
        text += (uint32_t)(strlen(commons[i].word) + strlen(commons[i].gloss));
    }
    for (uint32_t i = 0u; i < nc; ++i) {
        add(commons[i].word, strlen(commons[i].word));
        add(commons[i].gloss, strlen(commons[i].gloss));
    }
    end(1u, at);

    at = begin(2u);
    text = nf * 12u;
    for (uint32_t i = 0u; i < nf; ++i) {
        add32(text);
        add32(forms[i].base);
        add32((uint32_t)strlen(forms[i].form));
        text += (uint32_t)strlen(forms[i].form);
    }
    for (uint32_t i = 0u; i < nf; ++i) add(forms[i].form, strlen(forms[i].form));
    end(2u, at);

    /* The blocks are made first, to know their sizes. */
    static uint8_t raw[2][2048], packed[4096];
    uint32_t raw_len[2];
    const size_t here = dict_len;
    for (uint32_t b = 0u; b < 2u; ++b) {
        dict_len = here;
        for (uint32_t i = b * SPLIT; i < (b == 0u ? SPLIT : sizeof(entries) / sizeof(entries[0])); ++i) {
            const size_t start = dict_len;
            add32(0u);
            for (uint32_t k = 0u; k < 5u; ++k) field(k + 1u, entries[i][k]);
            set32(dict + start, (uint32_t)(dict_len - start - 4u));
        }
        raw_len[b] = (uint32_t)(dict_len - here);
        memcpy(raw[b], dict + here, raw_len[b]);
    }
    dict_len = here;
    static uint32_t scratch[4096];
    size_t size = 0u;
    const bool tight = ikb_lz4_encode_with_scratch(raw[1], raw_len[1], packed, sizeof(packed), scratch, &size) == IKB_OK &&
                       size < raw_len[1];
    at = begin(3u);
    for (uint32_t b = 0u; b < 2u; ++b) {
        const char *first = entries[b * SPLIT][0];
        const uint32_t n = b == 1u && tight ? (uint32_t)size : raw_len[b];
        add32(48u + (b == 0u ? 0u : (uint32_t)strlen(entries[0][0])));
        add16((uint32_t)strlen(first));
        add16(b == 1u && tight ? IKB_CODEC_LZ4_RAW : IKB_CODEC_RAW);
        add32(b == 0u ? 0u : raw_len[0]);
        add32(n);
        add32(raw_len[b]);
        add32(crc32_of(b == 1u && tight ? packed : raw[b], n));
    }
    for (uint32_t b = 0u; b < 2u; ++b) add(entries[b * SPLIT][0], strlen(entries[b * SPLIT][0]));
    end(3u, at);
    at = begin(4u);
    add(raw[0], raw_len[0]);
    add(tight ? packed : raw[1], tight ? size : raw_len[1]);
    end(4u, at);
    seal();
}

static void folder(const char *name)
{
    char path[512];
    (void)snprintf(path, sizeof(path), "%s/%s", root, name);
    (void)mkdir(path, 0755);
}
static void new_card(bool with_dict)
{
    clear_shelf();
    folder("cartos");
    folder("cartos/dict");
    folder("cartos/user");
    make_dict("zh-CN");
    if (with_dict) put("cartos/dict/en-zh.ikd", dict, dict_len);
}

/* ---- What an application asks for ---- */

static void vocabulary(cart_handle_t doc, uint16_t n)
{
    uint8_t req[CART_READER_STYLE_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_style_encode(&w, doc, &(cart_reader_style_t){24u, 150u, 16u, 20u, true, n});
    assert(!w.bad && drv_call(CART_READER_OP_SET_STYLE, req, w.len, NULL, NULL) == CART_OK);
}

typedef struct {
    cart_err_t err;
    uint16_t   flags;
    char       word[256], phonetic[256], meaning[1001], definition[1001];
} found_t;

static found_t *lookup(cart_handle_t doc, uint32_t offset, uint32_t length)
{
    static found_t f;
    memset(&f, 0, sizeof(f));
    uint8_t req[CART_READER_LOOKUP_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_lookup_encode(&w, doc, (cart_reader_loc_t){1u, offset}, length);
    f.err = drv_start(LOOK, CART_READER_OP_LOOKUP, req, w.len);
    if (f.err != CART_OK) return &f;
    wait_for(LOOK);
    const drv_result_t *r = drv_result(LOOK);
    f.err = r->err;
    if (f.err != CART_OK) return &f;
    cart_reader_word_t h;
    assert(cart_reader_word_decode(r->payload, r->len, &h));
    f.flags = h.flags;
    assert((r->handle != CART_HANDLE_INVALID) == ((h.flags & CART_READER_WORD_FOUND) != 0u));
    if (r->handle == CART_HANDLE_INVALID) return &f;
    const cart_blob_desc_t *b = (const cart_blob_desc_t *)cart_handle_get(env.host, r->handle, CART_TYPE_BLOB);
    assert(b && b->len == (size_t)h.word_len + h.phonetic_len + h.meaning_len + h.definition_len);
    const uint8_t *p = b->data;
    memcpy(f.word, p, h.word_len);
    memcpy(f.phonetic, p += h.word_len, h.phonetic_len);
    memcpy(f.meaning, p += h.phonetic_len, h.meaning_len);
    memcpy(f.definition, p + h.meaning_len, h.definition_len);
    drv_drop(r->handle);
    return &f;
}

static cart_err_t know(cart_handle_t doc, const char *word, bool on)
{
    uint8_t req[300];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_reader_know_encode(&w, doc, on, word, strlen(word));
    assert(!w.bad);
    const cart_err_t err = drv_start(KNOW, CART_READER_OP_KNOW, req, w.len);
    if (err != CART_OK) return err;
    wait_for(KNOW);
    return drv_result(KNOW)->err;
}

/* "First & best\nOne\xC2\xA0two three, four。\nRight side\nQuoted\nSecond half\n..." */
#define AT_BEST  8u
#define AT_ONE   13u
#define AT_TWO   18u
#define AT_THREE 22u
#define AT_FOUR  29u
#define AT_RIGHT 37u
#define AT_SIDE  43u
#define AT_QUOTE 48u

static void test_lookup(void)
{
    new_card(true);
    boot(true);
    const cart_handle_t doc = open_book("book.epub");
    assert((page(doc, 1u, 0u).at.flags & CART_READER_PAGE_ENGLISH) != 0u);
    assert(word(doc, AT_THREE, 5u).flags == CART_READER_SELECTION_WORD);
    (void)pick(doc, CART_READER_SELECT_CLEAR, 0, 0);
    const found_t *f = lookup(doc, AT_THREE, 5u);
    assert(f->err == CART_OK && f->flags == (CART_READER_WORD_FOUND | CART_READER_WORD_COMMON));
    assert(strcmp(f->word, "three") == 0 && strcmp(f->phonetic, "θri:") == 0);
    assert(strcmp(f->meaning, "num. 三\n三号") == 0 && strcmp(f->definition, "n. the cardinal number") == 0);
    /* By its base, in capitals, more than one word, and nothing. */
    f = lookup(doc, AT_BEST, 4u);
    assert(f->err == CART_OK && strcmp(f->word, "good") == 0 && (f->flags & CART_READER_WORD_COMMON) != 0u);
    f = lookup(doc, AT_ONE, 3u);
    assert(strcmp(f->word, "one") == 0 && f->definition[0] == '\0');
    f = lookup(doc, AT_RIGHT, 10u);
    assert(f->flags == CART_READER_WORD_FOUND && strcmp(f->word, "right side") == 0 && f->phonetic[0] == '\0');
    f = lookup(doc, AT_FOUR, 4u);
    assert(f->err == CART_OK && f->flags == 0u);
    assert(lookup(doc, 100000u, 4u)->err == CART_ERR_INVALID);
    finish();

    /* None there, or not one for this. */
    for (uint32_t i = 0u; i < 2u; ++i) {
        new_card(false);
        make_dict("de");
        if (i == 1u) put("cartos/dict/en-de.ikd", dict, dict_len);
        boot(true);
        const cart_handle_t d = open_book("book.epub");
        vocabulary(d, 4000u);
        assert((page(d, 1u, 0u).at.flags & (CART_READER_PAGE_ENGLISH | CART_READER_PAGE_GLOSSES)) == 0u);
        assert(word(d, AT_THREE, 5u).flags == 0u && lookup(d, AT_THREE, 5u)->err == CART_ERR_NOT_FOUND);
        assert(know(d, "three", true) == CART_ERR_NOT_FOUND);
        finish();
    }
}

/* A LOOK on each word of the page: a bit for those that have a gloss. */
static uint32_t glossed(cart_handle_t doc)
{
    static const uint32_t at[] = {AT_BEST, AT_ONE, AT_TWO, AT_THREE, AT_FOUR, AT_SIDE, AT_QUOTE};
    uint32_t seen = 0u;
    for (int y = 4; y < (int)H; y += 8) {
        for (int x = 4; x < (int)W; x += 6) {
            const cart_reader_selection_t s = pick(doc, CART_READER_SELECT_LOOK, x, y);
            for (uint32_t i = 0u; i < sizeof(at) / sizeof(at[0]); ++i) {
                if (s.length != 0u && s.at.offset == at[i]) seen |= 1u << i;
            }
            assert(s.length == 0u || (s.mark == 0u && s.flags == CART_READER_SELECTION_WORD));
        }
    }
    return seen;
}
#define ON_THREE (1u << 3)
#define ON_QUOTE (1u << 6)

static void test_glosses(void)
{
    new_card(true);
    boot(true);
    cart_handle_t doc = open_book("book.epub");
    vocabulary(doc, 0u);
    const shown_t none = page(doc, 1u, 0u);
    assert((none.at.flags & CART_READER_PAGE_GLOSSES) == 0u && glossed(doc) == 0u);
    /* "two" is a form of something everybody knows here; "side" is a name. */
    vocabulary(doc, 4000u);
    const shown_t both = page(doc, 1u, 0u);
    assert((both.at.flags & CART_READER_PAGE_GLOSSES) != 0u && both.look != none.look);
    assert(glossed(doc) == (ON_THREE | ON_QUOTE));
    vocabulary(doc, 4800u);
    const shown_t one = page(doc, 1u, 0u);
    assert(glossed(doc) == ON_THREE && one.look != both.look);
    vocabulary(doc, 5000u);
    const shown_t empty = page(doc, 1u, 0u);
    assert(glossed(doc) == 0u && (empty.at.flags & CART_READER_PAGE_GLOSSES) == 0u && empty.look != none.look);

    /* Known, by a form of it too; and no longer. */
    vocabulary(doc, 4000u);
    (void)page(doc, 1u, 0u);
    assert(know(doc, "Quoted", true) == CART_OK && page(doc, 1u, 0u).look == page(doc, 1u, 0u).look);
    assert(glossed(doc) == ON_THREE && know(doc, "four", true) == CART_ERR_NOT_FOUND);
    assert((lookup(doc, AT_QUOTE, 6u)->flags & CART_READER_WORD_KNOWN) != 0u);
    assert(know(doc, "three\xE2\x80\x99s", true) == CART_OK && glossed(doc) == 0u);
    assert(page(doc, 1u, 0u).look == empty.look);
    finish();
    boot(true);
    doc = open_book("book.epub");
    assert(page(doc, 1u, 0u).look == empty.look); /* with the style of before */
    assert(know(doc, "three", false) == CART_OK && know(doc, "quote", false) == CART_OK);
    assert(page(doc, 1u, 0u).look == both.look);
    finish();

    /* The style: for the next book too, and nothing is made of a damaged file. */
    uint8_t bad[28] = "CRS1";
    put("cartos/user/reading.set", bad, sizeof(bad));
    boot(true);
    assert(page(open_book("book.epub"), 1u, 0u).err == CART_OK);
    finish();
}

/* ---- The file ---- */

#define WORDS "cartos/user/en.ikw"

static uint8_t words[4096];
static size_t  words_len;

static void load_words(void)
{
    char path[512];
    (void)snprintf(path, sizeof(path), "%s/" WORDS, root);
    FILE *f = fopen(path, "rb");
    words_len = f ? fread(words, 1u, sizeof(words), f) : 0u;
    assert(!f || fclose(f) == 0);
}
static void save_words(void)
{
    set32(words + 16, (uint32_t)words_len - 32u);
    set32(words + 20, crc32_of(words + 32, words_len - 32u));
    put(WORDS, words, words_len);
}
static bool there(const char *name)
{
    char path[512];
    (void)snprintf(path, sizeof(path), "%s/%s", root, name);
    return access(path, F_OK) == 0;
}

static void test_file(void)
{
    new_card(true);
    boot(true);
    cart_handle_t doc = open_book("book.epub");
    vocabulary(doc, 4000u);
    const shown_t both = page(doc, 1u, 0u);
    assert(know(doc, "three", true) == CART_OK && know(doc, "three", true) == CART_OK);
    finish();
    load_words();
    assert(words_len > 32u && memcmp(words, "IKU1\1\0\4\0", 8u) == 0 && le(words + 12, 4u) == 1u);
    assert(le(words + 16, 4u) == words_len - 32u && le(words + 20, 4u) == crc32_of(words + 32, words_len - 32u));
    assert(le(words + 24, 4u) == 0u && le(words + 28, 4u) == 0u && le(words + 32, 4u) == words_len - 36u);
    assert(memcmp(words + 36, "\1\0\5\0three\2\0\1\0\1", 14u) == 0);

    /* Fields and records of a later version stay. */
    memcpy(words + words_len, "\x4D\0\3\0abc", 7u);
    words_len += 7u;
    set32(words + 32, (uint32_t)words_len - 36u);
    memcpy(words + words_len, "\6\0\0\0\x58\0\2\0zz", 10u);
    words_len += 10u;
    set32(words + 12, 2u);
    save_words();
    boot(true);
    doc = open_book("book.epub");
    vocabulary(doc, 4000u);
    assert(page(doc, 1u, 0u).look != both.look);
    assert(know(doc, "three", false) == CART_OK && know(doc, "good", true) == CART_OK);
    assert(page(doc, 1u, 0u).look == both.look);
    finish();
    load_words();
    assert(le(words + 12, 4u) == 3u && memcmp(words + 32u + 4u + le(words + 32, 4u) - 7u, "\x4D\0\3\0abc", 7u) == 0);
    assert(memcmp(words + 36u + le(words + 32, 4u), "\6\0\0\0\x58\0\2\0zz", 10u) == 0);

    /* A later version of the whole is left alone, what is damaged is put aside. */
    const size_t n = words_len;
    for (uint32_t i = 0u; i < 2u; ++i) {
        words[i == 0u ? 4 : n - 1u] ^= 2u;
        put(WORDS, words, n);
        boot(true);
        doc = open_book("book.epub");
        vocabulary(doc, 4000u);
        assert(page(doc, 1u, 0u).look == both.look);
        assert(know(doc, "three", true) == (i == 0u ? CART_ERR_VERSION : CART_OK));
        assert((page(doc, 1u, 0u).look == both.look) == (i == 0u));
        finish();
        assert(there(WORDS ".bad") == (i == 1u));
        load_words();
        assert(i == 1u || words_len == n);
        words[4] = 1u;
    }
}

/* Of a dictionary with an error anywhere the worst is that there is none. */
static void test_damage(void)
{
    new_card(true);
    const size_t n = dict_len;
    for (size_t at = 0u; at < n; at += at < 96u ? 3u : 7u) {
        make_dict("zh-CN");
        dict[at] ^= 0x15u;
        /* With the right sums, so that what is inside is looked at. */
        for (uint32_t i = 0u; i < 4u && at >= 96u; ++i) {
            set32(dict + 36u + 12u * i, crc32_of(dict + part_of(i), le(dict + 32u + 12u * i, 4u)));
        }
        seal();
        put("cartos/dict/en-zh.ikd", dict, n);
        boot(true);
        const cart_handle_t doc = open_book("book.epub");
        vocabulary(doc, 4000u);
        assert(page(doc, 1u, 0u).err == CART_OK);
        (void)lookup(doc, AT_THREE, 5u);
        (void)lookup(doc, AT_BEST, 4u);
        finish();
    }
}

/* Without memory the page comes all the same, and a file is the old or the new one. */
static void test_failures(void)
{
    for (uint32_t kind = 0u; kind < 3u; ++kind) {
        for (uint32_t at = 1u;; ++at) {
            new_card(true);
            boot(true);
            mod_ibreader_hold(mod, true);
            const cart_handle_t doc = open_book("book.epub");
            vocabulary(doc, 4000u);
            if (kind != 1u) (void)page(doc, 1u, 0u);
            card.err = CART_ERR_QUOTA;
            if (kind == 2u) card.fail_at = at;
            else heap_fail = at;
            cart_err_t err;
            if (kind == 1u) err = page(doc, 1u, 0u).err;
            else err = kind == 0u ? lookup(doc, AT_THREE, 5u)->err : know(doc, "three", true);
            const bool through = kind == 2u ? card.fail_at != 0u : heap_fail != 0u;
            card.fail_at = heap_fail = 0u;
            if (kind == 2u && err != CART_OK) assert(!there(WORDS) && glossed(doc) == (ON_THREE | ON_QUOTE));
            if (through) assert(err == CART_OK);
            else if (kind != 1u) assert(err != CART_OK);
            finish();
            if (through) break;
            assert(at < 60u);
        }
    }
}

/* With a folder: a card with the book and the dictionary there, for a replay. */
int main(int argc, char **argv)
{
    if (argc == 2) {
        assert(strlen(argv[1]) < sizeof(root));
        strcpy(root, argv[1]);
        (void)mkdir(root, 0755);
        new_card(true);
        make_book("words.epub", (gen_epub_t){.short_file = true});
        return 0;
    }
    strcpy(root, "/tmp/cartos-words.XXXXXX");
    assert(mkdtemp(root));
    make_book("book.epub", (gen_epub_t){0});
    test_lookup();
    test_glosses();
    test_file();
    test_damage();
    test_failures();
    each_file("", unlink_it, NULL);
    assert(rmdir(root) == 0);
    return 0;
}
