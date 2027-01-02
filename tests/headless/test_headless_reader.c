/* An app built from the SDK alone opens a document, turns pages and lets go of
 * the old ones, on the Reader preset with doubles for ui.tree and reader. */
#include "apps/app_reader.h"
#include "cart_profile.h"
#include "pixel_fixture.h"
#include "reading_manifest.h"
#include "stub_reader.h"
#include "stub_ui.h"

static const cart_static_app_t apps[] = {
    {"reading", reading_name, &reading_manifest, &app_reader, true, NULL, NULL}
};
static const cart_registry_t reg = {apps, 1u};

static hl_env_t       env;
static stub_ui_t      ui;
static stub_reader_t  reader;
static cart_service_t storage[2];

enum { TITLE = 2, CANVAS = 3 }; /* IDs in the order the app adds them */

static void boot(void)
{
    hl_init(&env, &reg, "reading", "reading");
    env.cfg.memory = cart_profile_reader.memory;
    hl_create(&env);
    stub_ui_init(&ui, &env.cfg.sys);
    stub_reader_init(&reader, &env, 1u);
    const cart_service_t impls[] = {ui.svc, reader.svc};
    uint32_t missing = 0u;
    assert(cart_profile_assemble(env.host, &cart_profile_reader, impls, 2u, storage, 2u, &missing) ==
           CART_OK);
    assert(missing != 0u); /* fs, kv, ... are reported, not faked */
    assert(cart_registry_check(env.host, &reg, "reading", NULL, NULL, NULL, NULL) == CART_OK);
    hl_start(&env, "reading");
}

static void finish(void)
{
    hl_finish(&env);
    stub_reader_deinit(&reader);
}

static uint32_t prefetches(void) { return atomic_load(&reader.prefetches); }

/* Lets the reader finish everything asked for so far and what follows from it.
 * Preparing the next page is counted apart. */
static uint32_t work(void)
{
    const uint32_t before = prefetches();
    uint32_t n = 0u;
    while (stub_reader_run_one(&reader)) {
        ++n;
        (void)hl_settle(&env);
    }
    return n - (prefetches() - before);
}

static void swipe(int32_t dir)
{
    const cart_ui_event_t e = {.kind = CART_UI_EV_SWIPE_PAGE, .node_id = CANVAS, .value = dir};
    stub_ui_emit(&ui, &env, &e);
    (void)hl_settle(&env);
}

static void key(uint32_t code)
{
    hl_post(&env, CART_EV_KEY, code, 0);
    (void)hl_settle(&env);
}

static uint32_t made(void) { return atomic_load(&reader.pages_made); }
static uint32_t live(void) { return made() - atomic_load(&reader.pages_freed); }
static const cart_surface_desc_t *shown(void) { return stub_ui_find(&ui, CANVAS)->surface; }
static bool title_is(const char *s) { return strcmp(stub_ui_find(&ui, TITLE)->text, s) == 0; }

static void test_turning_pages(void)
{
    boot();
    assert(title_is("opening") && !shown() && ui.hint == CART_REFRESH_AUTO);
    assert(work() == 2u && title_is("ready")); /* OPEN, RENDER */
    const cart_surface_desc_t *first = shown();
    assert(first && first->fmt == CART_PIX_I4 && fixture_matches(first));
    assert(reader.last_width == 480u && reader.last_height == 800u - STUB_UI_TOP_BAR_HEIGHT);
    assert(made() == 1u && live() == 1u);

    swipe(-1); /* already at the front */
    assert(work() == 0u && shown() == first);

    swipe(1);
    assert(shown() == first && live() == 1u); /* old page stays until the new one is up */
    assert(work() == 1u);
    assert(shown() != first && fixture_matches(shown()) && made() == 2u && live() == 1u);

    swipe(1); /* three while the first is still rendering */
    swipe(1);
    swipe(1);
    assert(work() == 3u && made() == 5u && live() == 1u);

    key(READER_KEY_LAST_PAGE);
    assert(work() == 1u && made() == 6u && live() == 1u);
    swipe(1);
    assert(work() == 0u);
    swipe(-1);
    assert(work() == 1u && live() == 1u);

    key(READER_KEY_STYLE); /* same place, new layout */
    assert(work() == 1u && made() == 8u && live() == 1u && title_is("ready"));

    /* A style set during a turn keeps the turn: first page, forward, restyle. */
    for (uint32_t i = 0u; i < 9u; ++i) swipe(-1);
    (void)work();
    swipe(-1);
    assert(work() == 0u);
    swipe(1);
    key(READER_KEY_STYLE);
    assert(work() == 2u);
    swipe(-1);
    assert(work() == 1u); /* there is a page before this one ... */
    swipe(-1);
    assert(work() == 0u && live() == 1u); /* ... and it is the first */

    /* Hiding TopBar triggers relayout and expands Canvas to the full display height. */
    key(READER_KEY_TOGGLE_BAR);
    assert(work() == 1u && reader.last_height == 800u && live() == 1u);
    key(READER_KEY_TOGGLE_BAR);
    assert(work() == 1u && reader.last_height == 800u - STUB_UI_TOP_BAR_HEIGHT && live() == 1u);
    finish();
}

static void test_looking_ahead(void)
{
    boot();
    (void)work();
    assert(prefetches() == 1u); /* behind the first page */
    swipe(1);
    swipe(1);
    assert(work() == 2u && prefetches() == 2u); /* only where the reader stops */
    swipe(-1);
    assert(work() == 1u && prefetches() == 2u); /* not when going back */
    swipe(1);
    assert(stub_reader_run_one(&reader)); /* the page; its successor is under way */
    (void)hl_settle(&env);
    swipe(1);
    assert(work() == 1u && prefetches() == 4u);
    key(READER_KEY_LAST_PAGE);
    assert(work() == 1u && prefetches() == 4u); /* nothing follows */
    finish();
}

static void test_first_render_failure_drops_doc(void)
{
    boot();
    assert(stub_reader_run_one(&reader)); /* OPEN finishes and queues initial RENDER */
    (void)hl_settle(&env);
    assert(atomic_load(&reader.docs_live) == 1u && title_is("opening"));
    env.fail_allocs = 1u; /* fail page allocation */
    assert(work() == 1u && title_is("failed") && !shown());
    assert(atomic_load(&reader.docs_live) == 0u);
    key(READER_KEY_OPEN);
    assert(work() == 2u && title_is("ready") && atomic_load(&reader.docs_live) == 1u);
    finish();
}

static void test_isolation_resume_and_turn_clamp(void)
{
    boot();
    assert(work() == 2u && title_is("ready"));

    /* CART_APP_MORE passes ev == NULL to cart_reader_ui_event without faulting. */
    key(READER_KEY_YIELD_ONCE);
    assert(title_is("resumed") && live() == 1u && shown() != NULL);

    /* At +16 queued turns, +1 is ignored while -1 cancels a queued forward turn. */
    swipe(1);
    for (uint32_t i = 0u; i < 17u; ++i) swipe(1);
    for (uint32_t i = 0u; i < 16u; ++i) swipe(-1);
    assert(work() == 1u && live() == 1u);

    /* reader_ui_close sends its own batch and leaves staged commands untouched. */
    key(READER_KEY_STAGE_CLOSE);
    assert(!shown() && live() == 0u && atomic_load(&reader.docs_live) == 0u);
    assert(title_is("ready"));
    key(READER_KEY_FLUSH_UI);
    assert(title_is("staged"));
    finish();
}

static void test_failures_keep_the_page(void)
{
    boot();
    env.fail_allocs = 1u; /* the document itself */
    assert(work() == 1u && title_is("failed") && !shown());
    assert(atomic_load(&reader.docs_live) == 0u);
    key(READER_KEY_OPEN);
    assert(work() == 2u && title_is("ready"));

    const cart_surface_desc_t *page = shown();
    swipe(1);
    env.fail_allocs = 1u; /* the next page */
    assert(work() == 1u && title_is("ready, last turn failed"));
    assert(shown() == page && live() == 1u && fixture_matches(page));
    swipe(1);
    assert(work() == 1u && shown() != page && live() == 1u);
    finish();
}

static void test_close_and_reopen(void)
{
    boot();
    key(READER_KEY_CLOSE); /* OPEN still unanswered */
    assert(title_is("closed"));
    key(READER_KEY_OPEN);
    assert(title_is("closed")); /* busy until the answer is in */
    assert(work() == 1u && atomic_load(&reader.docs_live) == 0u); /* late document dropped */
    key(READER_KEY_OPEN);
    assert(work() == 2u && live() == 1u);
    key(READER_KEY_CLOSE);
    assert(!shown() && live() == 0u && atomic_load(&reader.docs_live) == 0u);
    finish();
}

/* Exit with a page up and another queued; the relaunched app starts clean. */
static void test_leaving(void)
{
    boot();
    (void)work();
    for (uint32_t i = 0u; i < 100u; ++i) {
        swipe(1);
        const uint32_t gen = cart_host_app_gen(env.host);
        key(READER_KEY_EXIT);
        assert(cart_host_app_gen(env.host) != gen && live() == 0u && title_is("opening"));
        assert(work() == 2u && live() == 1u && atomic_load(&reader.docs_live) == 1u);
    }
    finish();
}

static atomic_bool stop_worker;

static void *worker(void *arg)
{
    (void)arg;
    while (!atomic_load(&stop_worker)) (void)stub_reader_run_one(&reader);
    return NULL;
}

/* Results arrive on another thread while the app turns pages and is replaced. */
static void test_worker_thread(void)
{
    pthread_t t;
    atomic_store(&stop_worker, false);
    hl_trace_enabled = false; /* order depends on the scheduler */
    boot();
    assert(pthread_create(&t, NULL, worker, NULL) == 0);
    for (uint32_t i = 0u; i < 200u; ++i) {
        if (i % 10u == 9u) {
            key(READER_KEY_EXIT);
        } else {
            swipe(i % 3u ? 1 : -1);
        }
    }
    cart_host_shutdown(env.host); /* then join, then destroy */
    atomic_store(&stop_worker, true);
    assert(pthread_join(t, NULL) == 0);
    finish();
}

int main(void)
{
    test_turning_pages();
    test_looking_ahead();
    test_failures_keep_the_page();
    test_first_render_failure_drops_doc();
    test_close_and_reopen();
    test_isolation_resume_and_turn_clamp();
    test_leaving();
    test_worker_thread();
    return 0;
}
