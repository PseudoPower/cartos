#include "sand.h"
#include <string.h>

/* A pivot with two satellites at right angles. On landing the bonds break:
 * each grain falls to its own resting place before matches are counted. */
void sand_point(const cluster_t *c, int i, int *x, int *y)
{
    static const int dx[] = {1, 0, -1, 0}, dy[] = {0, 1, 0, -1};
    const int d = (c->turn + i) % 4;
    *x = c->x + (i ? dx[d] : 0);
    *y = c->y + (i ? dy[d] : 0);
}

static bool fits(const sand_t *s, const cluster_t *c)
{
    for (int i = 0; i < STONES; ++i) {
        int x, y;
        sand_point(c, i, &x, &y);
        if (x < 0 || x >= COLS || y < 0 || y >= ROWS || s->well[y][x]) return false;
    }
    return true;
}

int sand_distance(const sand_t *s)
{
    cluster_t c = s->active;
    do { ++c.y; } while (fits(s, &c));
    return c.y - s->active.y - 1;
}

static void spawn(sand_t *s)
{
    s->active = s->next;
    s->next = (cluster_t){.x = COLS / 2, .y = 0};
    for (int i = 0; i < STONES; ++i) {
        s->rng ^= s->rng << 13;
        s->rng ^= s->rng >> 17;
        s->rng ^= s->rng << 5;
        s->next.sign[i] = (uint8_t)(1u + s->rng % SIGNS);
    }
    s->over = !fits(s, &s->active);
}

void sand_start(sand_t *s, uint32_t seed)
{
    memset(s, 0, sizeof(*s));
    s->rng = seed ? seed : 0x651b45adu;
    spawn(s);
    spawn(s);
}

uint32_t sand_period(const sand_t *s)
{
    const uint32_t stage = s->cleared / 20u;
    return stage >= 11u ? 120u : 700u - stage * 55u;
}

static void settle(sand_t *s)
{
    for (int x = 0; x < COLS; ++x) {
        int dest = ROWS;
        for (int y = ROWS - 1; y >= 0; --y) {
            if (s->well[y][x]) s->well[--dest][x] = s->well[y][x];
        }
        while (dest) s->well[--dest][x] = 0u;
    }
}

/* Bound the flood-fill worklist by the board area. Only orthogonal
 * neighbors connect. All groups in the same wave disappear together. */
static uint32_t clear_groups(sand_t *s)
{
    bool seen[ROWS][COLS] = {{false}};
    uint8_t queue[ROWS * COLS];
    uint32_t removed = 0u;
    for (int p = 0; p < ROWS * COLS; ++p) {
        const int x = p % COLS, y = p / COLS;
        const uint8_t sign = s->well[y][x];
        if (!sign || seen[y][x]) continue;
        seen[y][x] = true;
        queue[0] = (uint8_t)p;
        uint32_t n = 1u;
        for (uint32_t i = 0; i < n; ++i) {
            static const int dx[] = {0, 1, 0, -1}, dy[] = {-1, 0, 1, 0};
            for (int d = 0; d < 4; ++d) {
                const int a = queue[i] % COLS + dx[d], b = queue[i] / COLS + dy[d];
                if (a < 0 || a >= COLS || b < 0 || b >= ROWS || seen[b][a] || s->well[b][a] != sign) continue;
                seen[b][a] = true;
                queue[n++] = (uint8_t)(b * COLS + a);
            }
        }
        if (n < 4u) continue;
        removed += n;
        for (uint32_t i = 0; i < n; ++i) s->well[queue[i] / COLS][queue[i] % COLS] = 0u;
    }
    return removed;
}

void sand_resolve(sand_t *s)
{
    s->chain = 0u;
    for (;;) {
        settle(s);
        const uint32_t n = clear_groups(s);
        if (!n) return;
        ++s->chain;
        s->score += 25u * n * s->chain * (1u + s->cleared / 20u);
        s->cleared += n;
    }
}

static void land(sand_t *s)
{
    for (int i = 0; i < STONES; ++i) {
        int x, y;
        sand_point(&s->active, i, &x, &y);
        s->well[y][x] = s->active.sign[i];
    }
    sand_resolve(s);
    spawn(s);
}

void sand_action(sand_t *s, uint32_t key)
{
    if (key == CART_KEY_MENU) {
        if (s->over) sand_start(s, s->rng);
        else s->paused = !s->paused;
        return;
    }
    if (s->paused || s->over) return;
    cluster_t c = s->active;
    if (key == CART_KEY_UP) {
        static const int kick[] = {0, -1, 1, -2, 2};
        c.turn = (c.turn + 1) % 4;
        for (size_t i = 0; i < sizeof(kick) / sizeof(kick[0]); ++i) {
            c.x = s->active.x + kick[i];
            if (fits(s, &c)) { s->active = c; return; }
        }
        /* Make the other orientations available at the ceiling and floor. */
        c.x = s->active.x;
        c.y += c.y == 0 ? 1 : -1;
        if (fits(s, &c)) s->active = c;
    } else if (key == CART_KEY_LEFT || key == CART_KEY_RIGHT) {
        c.x += key == CART_KEY_LEFT ? -1 : 1;
        if (fits(s, &c)) s->active = c;
    } else if (key == CART_KEY_SELECT) {
        const int distance = sand_distance(s);
        s->score += 2u * (uint32_t)distance;
        s->active.y += distance;
        land(s);
    } else if (!key || key == CART_KEY_DOWN) {
        ++c.y;
        if (!fits(s, &c)) land(s);
        else {
            s->active = c;
            if (key) ++s->score;
        }
    }
}
