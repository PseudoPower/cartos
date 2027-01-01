/* Music from the library: folders and tracks in a list. The player goes through
 * a folder on its own, also without this application, which picks it up again at
 * the next start. A path may come with the start. Without a library service, for instance alone on
 * a host that has none, it plays that path or "music.wav". */
#include "cart_audio_v1.h"
#include "cart_library_v1.h"
#include "cart_settings_v1.h"
#include "cart_text.h"
#include "cart_ui.h"

#define ROWS        8u
#define SMALL_ROWS  6u /* what fits between title and keys */
#define KEYS        5u
#define STEP_MS     10000u
#define STEP_VOLUME 10u
#define PATH_CAP    (CART_AUDIO_URI_MAX + 1u)
#define NAME_CAP    (CART_LIBRARY_NAME_MAX + 1u)

typedef struct {
    uint32_t node;
    bool     is_dir;
    bool     current;
    char     name[NAME_CAP]; /* "" = nothing in this row */
} row_t;

typedef struct {
    uint16_t           audio;
    uint16_t           library; /* 0 = none */
    uint16_t           settings; /* 0 = none */
    bool               compact;
    bool               browsing; /* compact: the list is in front, not the player */
    bool               moves;    /* there is a picture that follows the sound */
    uint32_t           rows;     /* made for the list */
    uint32_t           player, lists, folder, visual, key[KEYS]; /* compact only */
    uint32_t           style;    /* of the picture */
    bool               truncated;
    bool               renamed; /* path is not the title yet */
    cart_err_t         refused; /* what PLAY answered */
    uint32_t           count;   /* of entries in dir */
    cart_err_t         dir_err;
    uint32_t           screen, title, status, time, volume, list; /* nodes, 0 = not on this screen */
    uint32_t           before, play, stop, after, back, forth, softer, louder;
    bool               named;   /* path is what the player has */
    bool               listed;  /* the list was made for the track that is current */
    uint32_t           track;   /* path belongs to */
    uint32_t           at;      /* entry of dir the list opens at */
    cart_audio_state_t now;
    cart_ui_t          ui;
    row_t              row[ROWS];
    char               dir[PATH_CAP];  /* shown, "" = the top */
    char               path[PATH_CAP]; /* playing, or to be played */
    char               other[PATH_CAP];
    char               line[96];
    uint8_t            io[1024];
    uint8_t            batch[3072];
} state_t;

/* ---- Paths ---- */

static size_t parent_len(const char *path)
{
    size_t n = strlen(path);
    while (n != 0u && path[n - 1u] != '/') --n;
    return n != 0u ? n - 1u : 0u;
}

static const char *base_name(const char *path)
{
    const size_t n = parent_len(path);
    return path[n] == '/' ? path + n + 1u : path;
}

/* out must not be dir. False if it is too long. */
static bool join(char *out, const char *dir, size_t dir_len, const char *name, size_t len)
{
    if (dir_len + 1u + len >= PATH_CAP) return false;
    memcpy(out, dir, dir_len);
    if (dir_len != 0u) out[dir_len++] = '/';
    memcpy(out + dir_len, name, len);
    out[dir_len + len] = '\0';
    return true;
}

static bool is_current(const state_t *s, const row_t *r)
{
    const size_t n = parent_len(s->path);
    return !r->is_dir && r->name[0] != '\0' && strlen(s->dir) == n && memcmp(s->dir, s->path, n) == 0 &&
           strcmp(base_name(s->path), r->name) == 0;
}

/* ---- Services ---- */

static cart_err_t refresh(state_t *s)
{
    uint8_t resp[CART_AUDIO_STATE_SIZE];
    size_t len = sizeof(resp);
    const cart_err_t err = cart_svc_call(s->audio, CART_AUDIO_OP_GET_STATE, NULL, 0u, resp, &len);
    if (err != CART_OK) return err;
    return cart_audio_state_decode(resp, len, &s->now) ? CART_OK : CART_ERR_FAULT;
}

static void start_track(state_t *s)
{
    cart_wr_t w = cart_wr_init(s->io, sizeof(s->io));
    cart_audio_play_encode(&w, s->path, strlen(s->path));
    uint8_t track[4];
    size_t len = sizeof(track);
    s->refused = w.bad ? CART_ERR_INVALID
                       : cart_svc_call(s->audio, CART_AUDIO_OP_PLAY_FOLDER, w.buf, w.len, track, &len);
    if (s->refused == CART_OK) {
        cart_rd_t r = cart_rd_init(track, len);
        s->track = cart_rd_u32(&r);
        s->named = true;
    }
    s->renamed = true;
}

/* What the player has: from before this application was left, or the next one. */
static bool recall(state_t *s)
{
    size_t len = sizeof(s->io);
    const uint8_t *uri = NULL;
    uint16_t n = 0u;
    if (cart_svc_call(s->audio, CART_AUDIO_OP_GET_URI, NULL, 0u, s->io, &len) != CART_OK || len > sizeof(s->io) ||
        !cart_audio_play_decode(s->io, len, &uri, &n)) {
        return false;
    }
    memcpy(s->path, uri, n);
    s->path[n] = '\0';
    s->track = s->now.track;
    s->named = s->renamed = true;
    s->listed = false;
    return true;
}

static cart_err_t open_dir(const state_t *s, const char *dir, size_t dir_len, cart_library_info_t *info)
{
    uint8_t resp[CART_LIBRARY_INFO_SIZE];
    size_t len = sizeof(resp);
    const cart_err_t err = cart_svc_call(s->library, CART_LIBRARY_OP_OPEN, (const uint8_t *)dir, dir_len, resp, &len);
    if (err != CART_OK) return err;
    return len <= sizeof(resp) && cart_library_info_decode(resp, len, info) ? CART_OK : CART_ERR_FAULT;
}

/* One page into io. Items follow in *r. */
static cart_err_t fetch(state_t *s, uint32_t offset, uint16_t limit, cart_rd_t *r, cart_library_head_t *h)
{
    uint8_t req[CART_LIBRARY_REQ_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_library_req_encode(&w, offset, limit);
    size_t len = sizeof(s->io);
    const cart_err_t err = cart_svc_call(s->library, CART_LIBRARY_OP_LIST, req, sizeof(req), s->io, &len);
    if (err != CART_OK) return err;
    *r = cart_rd_init(s->io, len);
    if (len > sizeof(s->io) || !cart_library_head_decode(r, h) || h->count > limit ||
        h->next_offset != offset + h->count || (h->count == 0u && (uint32_t)h->flags != CART_LIBRARY_PAGE_END)) {
        return CART_ERR_FAULT;
    }
    return CART_OK;
}

/* Where a name stands in the folder opened last, 0 if it does not. */
static uint32_t index_of(state_t *s, const char *name)
{
    const size_t len = strlen(name);
    cart_library_head_t h = {0u, 0u, 0u};
    while (len != 0u) {
        const uint32_t first = h.next_offset;
        cart_rd_t r;
        cart_library_item_t it;
        if (fetch(s, first, UINT16_MAX, &r, &h) != CART_OK) break;
        for (uint16_t i = 0u; i < h.count && cart_library_item_decode(&r, &it); ++i) {
            if (it.len == len && memcmp(it.name, name, len) == 0) return first + i;
        }
        if ((uint32_t)h.flags == CART_LIBRARY_PAGE_END) break;
    }
    return 0u;
}

/* name: what the list opens at, "" = the top */
static void browse(state_t *s, const char *name)
{
    cart_library_info_t info = {0u, 0u};
    s->dir_err = open_dir(s, s->dir, strlen(s->dir), &info);
    s->count = s->dir_err == CART_OK ? info.count : 0u;
    s->truncated = (info.flags & (uint32_t)CART_LIBRARY_TRUNCATED) != 0u;
    s->at = s->count != 0u ? index_of(s, name) : 0u;
}

/* The first of the folder shown, to path. */
static bool first_track(state_t *s)
{
    cart_library_head_t h = {0u, 0u, 0u};
    while (s->count != 0u) {
        cart_rd_t r;
        cart_library_item_t it;
        if (fetch(s, h.next_offset, UINT16_MAX, &r, &h) != CART_OK) break;
        for (uint16_t i = 0u; i < h.count && cart_library_item_decode(&r, &it); ++i) {
            if (it.kind == CART_LIBRARY_FILE) return join(s->path, s->dir, strlen(s->dir), it.name, it.len);
        }
        if ((uint32_t)h.flags == CART_LIBRARY_PAGE_END) break;
    }
    return false;
}

/* ---- What is on the screen ---- */

static const char *status_text(const state_t *s)
{
    const cart_audio_state_t *a = &s->now;
    switch (a->status) {
    case CART_AUDIO_LOADING: return "正在打开";
    case CART_AUDIO_PLAYING: return "正在播放";
    case CART_AUDIO_PAUSED:  return "已暂停";
    case CART_AUDIO_ENDED:   return "播放结束";
    case CART_AUDIO_ERROR:
        switch (a->error) {
        case CART_ERR_NOT_FOUND: return "找不到文件";
        case CART_ERR_DENIED:    return "不允许打开这个位置";
        case CART_ERR_FAULT:     return "文件已损坏，或者不是音乐";
        case CART_ERR_VERSION:   return "不支持这种格式";
        default:                 return "播放失败";
        }
    default:
        if (s->named && a->position_ms != 0u) return "上次听到这里";
        if (s->library == 0u || s->compact) return "未播放"; /* the list has a line of its own */
        return s->dir_err != CART_OK ? "读取目录失败" : s->count == 0u ? "这里没有音乐"
               : s->truncated ? "未播放，曲目太多，没有列全" : "未播放";
    }
}

static void enable(state_t *s, uint32_t node, bool on)
{
    if (node != 0u) cart_ui_set(&s->ui, node, CART_UI_PROP_ENABLED, on ? 1u : 0u);
}

/* Without the ending. */
static void put_track_name(state_t *s, uint32_t node, const char *name)
{
    size_t n = strlen(name);
    if (n > 4u && name[n - 4u] == '.') n -= 4u;
    cart_ui_put_text(&s->ui.w, node, CART_UI_PROP_TEXT, name, n);
}

static void set_key(state_t *s, uint32_t i, const char *text, uint32_t key)
{
    cart_ui_text(&s->ui, s->key[i], CART_UI_PROP_TEXT, text);
    cart_ui_set(&s->ui, s->key[i], CART_UI_PROP_KEY, key);
}

/* The page in front and what the keys below it do there. */
static void show_page(state_t *s)
{
    cart_ui_set(&s->ui, s->player, CART_UI_PROP_VISIBLE, s->browsing ? 0u : 1u);
    if (s->lists != 0u) cart_ui_set(&s->ui, s->lists, CART_UI_PROP_VISIBLE, s->browsing ? 1u : 0u);
    if (s->browsing) {
        const char *name = s->dir[0] != '\0' ? base_name(s->dir) : "音乐";
        cart_ui_text(&s->ui, s->folder, CART_UI_PROP_TEXT,
                     s->dir_err != CART_OK ? "读取目录失败" : s->count == 0u ? "这里没有音乐"
                     : s->truncated ? "曲目太多，没有列全" : name);
        set_key(s, 0u, s->dir[0] != '\0' ? "上级" : "桌面", CART_KEY_BACK);
        set_key(s, 1u, "上一页", CART_KEY_LEFT);
        set_key(s, 2u, "打开", CART_KEY_SELECT);
        set_key(s, 3u, "下一页", CART_KEY_RIGHT);
        set_key(s, 4u, "播放页", 0u);
    } else {
        set_key(s, 0u, s->library != 0u ? "列表" : "桌面", CART_KEY_BACK);
        set_key(s, 1u, s->library != 0u ? "上一首" : "", CART_KEY_PREV);
        set_key(s, 2u, s->now.status == CART_AUDIO_PLAYING ? "暂停" : "播放", CART_KEY_MENU);
        set_key(s, 3u, s->library != 0u ? "下一首" : "", CART_KEY_NEXT);
        set_key(s, 4u, s->moves ? "特效" : "", 0u);
    }
}

static cart_err_t show(state_t *s)
{
    const cart_audio_state_t *a = &s->now;
    const bool loaded = a->status == CART_AUDIO_PLAYING || a->status == CART_AUDIO_PAUSED;
    cart_ui_t *ui = &s->ui;
    if (s->renamed && s->path[0] != '\0') put_track_name(s, s->title, base_name(s->path));
    else if (s->renamed) cart_ui_text(ui, s->title, CART_UI_PROP_TEXT, s->compact ? "音乐" : "");
    s->renamed = false;
    cart_text_t t = cart_text(s->line, sizeof(s->line));
    cart_text_add(&t, status_text(s));
    if (a->skipped != 0u) {
        cart_text_add(&t, "，跳过 ");
        cart_text_u32(&t, a->skipped);
        cart_text_add(&t, s->compact ? " 个" : " 个损坏的文件");
    }
    cart_ui_text(ui, s->status, CART_UI_PROP_TEXT, s->line);
    /* On one line an explanation needs the room of the numbers. */
    const bool explains = s->compact && ((a->status == CART_AUDIO_IDLE && a->position_ms == 0u) ||
                                        a->status == CART_AUDIO_ERROR);
    t = cart_text(s->line, sizeof(s->line));
    if (!explains) {
        cart_text_time(&t, a->position_ms);
        cart_text_add(&t, " / ");
        cart_text_time(&t, a->duration_ms);
    }
    cart_ui_text(ui, s->time, CART_UI_PROP_TEXT, s->line);
    t = cart_text(s->line, sizeof(s->line));
    if (!explains && !(s->compact && a->skipped != 0u)) {
        cart_text_add(&t, "音量 ");
        cart_text_u32(&t, a->volume);
    }
    cart_ui_text(ui, s->volume, CART_UI_PROP_TEXT, s->line);
    if (s->compact) show_page(s);
    else cart_ui_text(ui, s->play, CART_UI_PROP_TEXT, a->status == CART_AUDIO_PLAYING ? "暂停" : "播放");
    enable(s, s->play, a->status != CART_AUDIO_LOADING);
    enable(s, s->stop, loaded);
    enable(s, s->back, loaded);
    enable(s, s->forth, loaded);
    for (uint32_t i = 0u; i < s->rows && s->list != 0u; ++i) {
        row_t *r = &s->row[i];
        const bool current = is_current(s, r);
        if (r->current == current) continue;
        r->current = current;
        cart_ui_text(ui, r->node, CART_UI_PROP_DETAIL, current ? "当前" : "");
    }
    return cart_ui_commit(ui, CART_REFRESH_FAST);
}

/* The list turned to another page, or to another folder. */
static cart_err_t fill(state_t *s, uint32_t first, uint32_t count)
{
    for (uint32_t i = 0u; i < s->rows; ++i) {
        row_t *r = &s->row[i];
        r->name[0] = '\0';
        r->current = false;
        if (i < count) {
            cart_rd_t rd;
            cart_library_head_t h;
            cart_library_item_t it;
            /* Empty if the folder has gone away meanwhile. */
            if (fetch(s, first + i, 1u, &rd, &h) == CART_OK && h.count != 0u && cart_library_item_decode(&rd, &it)) {
                r->is_dir = it.kind == CART_LIBRARY_DIR;
                memcpy(r->name, it.name, it.len);
                r->name[it.len] = '\0';
            }
        }
        cart_ui_set(&s->ui, r->node, CART_UI_PROP_ITEM_INDEX, r->name[0] != '\0' ? first + i : UINT32_MAX);
        if (r->name[0] == '\0') continue;
        r->current = is_current(s, r);
        if (r->is_dir) cart_ui_text(&s->ui, r->node, CART_UI_PROP_TEXT, r->name);
        else put_track_name(s, r->node, r->name);
        cart_ui_text(&s->ui, r->node, CART_UI_PROP_DETAIL, r->is_dir ? "文件夹" : r->current ? "当前" : "");
        const cart_err_t err = cart_ui_commit(&s->ui, CART_REFRESH_AUTO); /* long names, one at a time */
        if (err != CART_OK) return err;
    }
    return cart_ui_commit(&s->ui, CART_REFRESH_AUTO);
}

static uint32_t button(cart_ui_t *ui, uint32_t parent, const char *text)
{
    const uint32_t id = cart_ui_add(ui, CART_UI_ROW_BTN, parent);
    cart_ui_text(ui, id, CART_UI_PROP_TEXT, text);
    cart_ui_set(ui, id, CART_UI_PROP_WEIGHT, 1u);
    return id;
}

static uint32_t centred(cart_ui_t *ui, uint32_t parent, uint32_t style)
{
    const uint32_t id = cart_ui_add(ui, CART_UI_TEXT, parent);
    cart_ui_set(ui, id, CART_UI_PROP_ALIGN, 1u);
    cart_ui_set(ui, id, CART_UI_PROP_STYLE, style);
    return id;
}

/* A new one for every folder. */
static void add_list(state_t *s)
{
    cart_ui_t *ui = &s->ui;
    s->list = cart_ui_add(ui, CART_UI_LIST_VIEW, s->compact ? s->lists : s->screen);
    cart_ui_set(ui, s->list, CART_UI_PROP_ITEM_COUNT, s->count);
    cart_ui_set(ui, s->list, CART_UI_PROP_PAGE_SIZE, s->rows);
    if (s->at != 0u) cart_ui_set(ui, s->list, CART_UI_PROP_ITEM_INDEX, s->at);
    s->listed = true;
    for (uint32_t i = 0u; i < s->rows; ++i) {
        s->row[i].node = cart_ui_add(ui, CART_UI_ROW_BTN, s->list);
        s->row[i].name[0] = '\0';
        s->row[i].current = false;
        cart_ui_set(ui, s->row[i].node, CART_UI_PROP_ITEM_INDEX, UINT32_MAX); /* nowhere */
    }
}

static uint32_t page(state_t *s)
{
    const uint32_t id = cart_ui_add(&s->ui, CART_UI_COLUMN, s->screen);
    cart_ui_set(&s->ui, id, CART_UI_PROP_WEIGHT, 1u);
    return id;
}

/* Two pages, the player and the list, over one row of keys. */
static void build_compact(state_t *s)
{
    cart_ui_t *ui = &s->ui;
    s->player = page(s);
    s->title = cart_ui_add(ui, CART_UI_TOP_BAR, s->player);
    const uint32_t row = cart_ui_add(ui, CART_UI_ROW, s->player);
    cart_ui_set(ui, row, CART_UI_PROP_GAP, 8u);
    cart_ui_set(ui, row, CART_UI_PROP_PADDING, 2u);
    s->status = cart_ui_add(ui, CART_UI_TEXT, row);
    cart_ui_set(ui, s->status, CART_UI_PROP_WEIGHT, 1u);
    s->time = cart_ui_add(ui, CART_UI_TEXT, row);
    s->volume = cart_ui_add(ui, CART_UI_TEXT, row);
    if (s->moves) {
        s->visual = cart_ui_add(ui, CART_UI_VISUAL, s->player);
        cart_ui_set(ui, s->visual, CART_UI_PROP_VALUE, s->style);
    }
    if (s->library != 0u) {
        s->lists = page(s);
        s->folder = cart_ui_add(ui, CART_UI_TOP_BAR, s->lists);
    }
    const uint32_t bar = cart_ui_add(ui, CART_UI_KEY_BAR, s->screen);
    for (uint32_t i = 0u; i < KEYS; ++i) s->key[i] = cart_ui_add(ui, CART_UI_ROW_BTN, bar);
}

static void build_full(state_t *s)
{
    cart_ui_t *ui = &s->ui;
    cart_ui_text(ui, cart_ui_add(ui, CART_UI_TOP_BAR, s->screen), CART_UI_PROP_TEXT, "音乐");
    const uint32_t body = cart_ui_add(ui, CART_UI_COLUMN, s->screen);
    cart_ui_set(ui, body, CART_UI_PROP_PADDING, 24u);
    cart_ui_set(ui, body, CART_UI_PROP_GAP, 16u);
    s->title = centred(ui, body, 1u);
    s->status = centred(ui, body, 0u);
    s->time = centred(ui, body, 0u);
    uint32_t row = cart_ui_add(ui, CART_UI_ROW, body);
    if (s->library != 0u) s->before = button(ui, row, "上一首");
    s->play = button(ui, row, "播放");
    s->stop = button(ui, row, "停止");
    if (s->library != 0u) s->after = button(ui, row, "下一首");
    row = cart_ui_add(ui, CART_UI_ROW, body);
    s->back = button(ui, row, "后退 10 秒");
    s->forth = button(ui, row, "前进 10 秒");
    s->volume = centred(ui, body, 0u);
    row = cart_ui_add(ui, CART_UI_ROW, body);
    s->softer = button(ui, row, "减小音量");
    s->louder = button(ui, row, "增大音量");
}

/* way 0 asks, else the next style. False without the service. */
static bool kept_style(state_t *s, int32_t way)
{
    uint8_t req[CART_SETTINGS_STEP_SIZE], resp[CART_SETTINGS_VALUE_SIZE];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    if (way != 0) cart_settings_step_encode(&w, CART_SETTING_VISUAL, way);
    else cart_wr_u32(&w, CART_SETTING_VISUAL);
    size_t len = sizeof(resp);
    uint32_t v = 0u;
    if (s->settings == 0u ||
        cart_svc_call(s->settings, way != 0 ? CART_SETTINGS_OP_STEP : CART_SETTINGS_OP_GET, req, w.len, resp, &len) !=
            CART_OK ||
        len > sizeof(resp) || !cart_settings_u32_decode(resp, len, &v) || v > 1u) {
        return false;
    }
    s->style = v;
    return true;
}

static cart_err_t start(state_t *s, const cart_event_t *ev)
{
    uint16_t ui_svc = 0u;
    cart_err_t err = cart_svc_bind(CART_UI_SERVICE, CART_UI_VERSION, &ui_svc);
    if (err == CART_OK) err = cart_svc_bind(CART_AUDIO_SERVICE, CART_AUDIO_VERSION, &s->audio);
    if (err == CART_OK) err = refresh(s);
    if (err != CART_OK) return err;
    if (cart_svc_bind(CART_LIBRARY_SERVICE, CART_LIBRARY_VERSION, &s->library) != CART_OK) s->library = 0u;
    if (cart_svc_bind(CART_SETTINGS_SERVICE, CART_SETTINGS_VERSION, &s->settings) != CART_OK) s->settings = 0u;

    s->track = s->now.track;
    if (ev->payload_len != 0u) memcpy(s->path, ev->payload, ev->payload_len); /* zeroed behind it */
    else if (!recall(s) && s->library == 0u) memcpy(s->path, "music.wav", sizeof("music.wav"));
    s->renamed = true;
    if (s->library != 0u) {
        memcpy(s->dir, s->path, parent_len(s->path)); /* zeroed behind it */
        browse(s, base_name(s->path));
        if (s->dir_err != CART_OK && s->dir[0] != '\0') {
            s->dir[0] = '\0';
            browse(s, "");
        }
    }

    cart_ui_t *ui = &s->ui;
    cart_ui_init(ui, ui_svc, s->batch, sizeof(s->batch));
    cart_ui_metrics_t m;
    err = cart_ui_metrics(ui, &m);
    if (err != CART_OK) return err;
    s->compact = m.height <= CART_UI_COMPACT_HEIGHT;
    s->rows = s->compact ? SMALL_ROWS : ROWS;
    s->moves = (m.caps & (uint32_t)CART_UI_CAP_VISUAL) != 0u;
    s->browsing = s->compact && s->library != 0u && s->now.status == CART_AUDIO_IDLE && s->now.position_ms == 0u &&
                  ev->payload_len == 0u;
    (void)kept_style(s, 0);
    s->screen = cart_ui_add(ui, CART_UI_SCREEN, 0u);
    if (s->compact) build_compact(s);
    else build_full(s);
    if (s->library != 0u) add_list(s);
    err = cart_ui_commit(ui, CART_REFRESH_FULL);
    return err == CART_OK ? show(s) : err;
}

/* ---- What the person does ---- */

static void show_dir(state_t *s, const char *name)
{
    browse(s, name);
    cart_ui_remove(&s->ui, s->list);
    add_list(s);
}

/* The player itself goes past damage, but says what is wrong with one picked here. */
static void play_it(state_t *s)
{
    s->browsing = false;
    start_track(s);
    s->listed = true; /* it was picked from there */
}

static void play_any(state_t *s)
{
    if (s->path[0] == '\0' && !first_track(s)) memcpy(s->path, "music.wav", sizeof("music.wav"));
    play_it(s);
}

static void step(state_t *s, int32_t way)
{
    uint8_t req[4];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_i32(&w, way);
    if (!s->named) play_any(s);
    else s->refused = cart_svc_call(s->audio, CART_AUDIO_OP_STEP, req, w.len, NULL, NULL);
}

/* The player may have moved on since the last event, so what it answers to a
 * command that came too late does not matter. */
static void command(const state_t *s, uint16_t op, const cart_wr_t *w)
{
    (void)cart_svc_call(s->audio, op, w ? w->buf : NULL, w ? w->len : 0u, NULL, NULL);
}

static void toggle(state_t *s)
{
    if (s->now.status == CART_AUDIO_LOADING) return;
    if (s->now.status == CART_AUDIO_PLAYING) {
        command(s, CART_AUDIO_OP_PAUSE, NULL);
    } else if (s->now.status == CART_AUDIO_PAUSED) {
        command(s, CART_AUDIO_OP_RESUME, NULL);
    } else if (s->named && s->now.status != CART_AUDIO_ERROR) { /* from where it was left */
        s->refused = cart_svc_call(s->audio, CART_AUDIO_OP_RESUME, NULL, 0u, NULL, NULL);
    } else {
        play_any(s);
    }
}

static void seek(const state_t *s, bool forward)
{
    const cart_audio_state_t *a = &s->now;
    const uint32_t left = a->duration_ms > a->position_ms ? a->duration_ms - a->position_ms : 0u;
    uint8_t req[4];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_wr_u32(&w, forward ? a->position_ms + (left < STEP_MS ? left : STEP_MS)
                            : a->position_ms > STEP_MS ? a->position_ms - STEP_MS : 0u);
    command(s, CART_AUDIO_OP_SEEK, &w);
}

static void set_volume(const state_t *s, bool up)
{
    const uint32_t v = s->now.volume;
    const uint32_t to = up ? (v + STEP_VOLUME < 100u ? v + STEP_VOLUME : 100u) : v > STEP_VOLUME ? v - STEP_VOLUME : 0u;
    uint8_t req[4];
    cart_wr_t w = cart_wr_init(req, sizeof(req));
    cart_audio_volume_encode(&w, (uint8_t)to);
    command(s, CART_AUDIO_OP_SET_VOLUME, &w);
}

static void picked(state_t *s, const row_t *r)
{
    if (!join(s->other, s->dir, strlen(s->dir), r->name, strlen(r->name))) {
        s->refused = CART_ERR_OVERFLOW;
    } else if (r->is_dir) {
        memcpy(s->dir, s->other, sizeof(s->dir));
        show_dir(s, "");
    } else {
        memcpy(s->path, s->other, sizeof(s->path));
        play_it(s);
    }
}

/* From the list to the player, and there to the next picture. */
static void last_key(state_t *s)
{
    if (s->browsing) {
        s->browsing = false;
    } else if (s->moves) {
        if (!kept_style(s, 1)) s->style ^= 1u;
        cart_ui_set(&s->ui, s->visual, CART_UI_PROP_VALUE, s->style);
    }
}

static void go_back(state_t *s)
{
    if (s->compact && !s->browsing) {
        s->browsing = true;
        /* To what plays now, if that has changed since the list was made. */
        if (s->listed || s->library == 0u) return;
        memset(s->dir, 0, sizeof(s->dir));
        memcpy(s->dir, s->path, parent_len(s->path));
        show_dir(s, base_name(s->path));
        return;
    }
    memcpy(s->other, base_name(s->dir), strlen(base_name(s->dir)) + 1u);
    s->dir[parent_len(s->dir)] = '\0';
    show_dir(s, s->other); /* at the folder just left */
}

static void pressed(state_t *s, uint32_t node)
{
    if (node == s->play) toggle(s);
    else if (node == s->stop) command(s, CART_AUDIO_OP_STOP, NULL);
    else if (node == s->before || node == s->after) step(s, node == s->before ? -1 : 1);
    else if (node == s->back || node == s->forth) seek(s, node == s->forth);
    else if (node == s->softer || node == s->louder) set_volume(s, node == s->louder);
    else if (s->compact && node == s->key[KEYS - 1u]) last_key(s);
    for (uint32_t i = 0u; i < s->rows; ++i) {
        if (node == s->row[i].node && s->row[i].name[0] != '\0') {
            picked(s, &s->row[i]);
            return;
        }
    }
}

/* False if nothing can have changed. */
static bool handled(state_t *s, const cart_event_t *ev)
{
    cart_ui_event_t e;
    cart_audio_event_kind_t kind;
    cart_audio_state_t told;
    if (cart_audio_event_decode(ev, s->audio, &kind, &told)) { /* now may be newer than the event */
        if (s->now.track != s->track) (void)recall(s);
    } else if (ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_BACK) {
        go_back(s);
    } else if (ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_MENU) {
        toggle(s);
    } else if (ev->type == CART_EV_KEY && s->compact && !s->browsing && ev->arg0 == CART_KEY_SELECT) {
        toggle(s);
    } else if (ev->type == CART_EV_KEY && s->compact && !s->browsing &&
               (ev->arg0 == CART_KEY_LEFT || ev->arg0 == CART_KEY_RIGHT)) {
        seek(s, ev->arg0 == CART_KEY_RIGHT);
    } else if (ev->type == CART_EV_KEY && (ev->arg0 == CART_KEY_PREV || ev->arg0 == CART_KEY_NEXT)) {
        step(s, ev->arg0 == CART_KEY_PREV ? -1 : 1);
    } else if (cart_ui_event_decode(ev, s->ui.svc_id, &e) && e.kind == CART_UI_EV_CLICK) {
        pressed(s, e.node_id);
    } else {
        return false;
    }
    return true;
}

static cart_app_result_t on_event(void *state, const cart_event_t *ev)
{
    state_t *s = (state_t *)state;
    if (!ev) return CART_APP_WAIT;
    if (ev->type == CART_EV_APP_START) return start(s, ev) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
    if (ev->type == CART_EV_KEY && ev->arg0 == CART_KEY_BACK && s->dir[0] == '\0' &&
        (!s->compact || s->browsing || s->library == 0u)) {
        return CART_APP_EXIT;
    }
    cart_ui_event_t e;
    if (cart_ui_event_decode(ev, s->ui.svc_id, &e) && e.kind == CART_UI_EV_LIST_REQUEST_RANGE) {
        if (e.node_id != s->list) return CART_APP_WAIT; /* of the folder before */
        return fill(s, e.start, e.count) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
    }
    s->refused = CART_OK;
    if (refresh(s) != CART_OK) return CART_APP_FAIL;
    if (!handled(s, ev)) return CART_APP_WAIT;
    if (refresh(s) != CART_OK) return CART_APP_FAIL;
    if (s->refused != CART_OK) {
        s->now.status = CART_AUDIO_ERROR;
        s->now.error = (int32_t)s->refused;
    }
    return show(s) == CART_OK ? CART_APP_WAIT : CART_APP_FAIL;
}

const cart_app_entry_t app_music = {sizeof(state_t), on_event};
