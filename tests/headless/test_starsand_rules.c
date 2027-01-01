#include "sand.h"
#include <string.h>

#undef NDEBUG
#include <assert.h>

static void chains(void)
{
    sand_t s;
    sand_start(&s, 1u);
    /* Three circles with a fourth separated by a vertical stack of diamonds. */
    for (int i = 0; i < 4; ++i) s.well[ROWS - 1 - i][3] = 1;
    for (int i = 0; i < 3; ++i) s.well[ROWS - 1][i] = 2;
    s.well[ROWS - 5][3] = 2;
    sand_resolve(&s);
    assert(s.cleared == 8u && s.score == 300u && s.chain == 2u);
    assert(sand_period(&s) == 700u);
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 3; ++j) s.well[i][j] = 1;
    }
    sand_resolve(&s);
    assert(s.cleared == 20u && sand_period(&s) == 645u);
    s.cleared = 1000u;
    assert(sand_period(&s) == 120u);
}

static void actions(void)
{
    sand_t s;
    sand_start(&s, 0u);
    for (int i = 0; i < COLS; ++i) sand_action(&s, CART_KEY_RIGHT);
    assert(s.active.x == COLS - 1);
    sand_action(&s, CART_KEY_DOWN);
    assert(s.score == 1u);
    for (int i = 0; i < 3; ++i) sand_action(&s, CART_KEY_UP);
    assert(s.active.x == COLS - 2 && s.active.turn == 3);
    sand_action(&s, CART_KEY_MENU);
    sand_action(&s, CART_KEY_SELECT);
    assert(s.paused && s.score == 1u);
    sand_action(&s, CART_KEY_MENU);
    const uint32_t points = (uint32_t)sand_distance(&s) * 2u;
    sand_action(&s, CART_KEY_SELECT);
    assert(s.score == 1u + points);
    for (int i = 0; !s.over && i < 100; ++i) sand_action(&s, CART_KEY_SELECT);
    assert(s.over);
    sand_action(&s, CART_KEY_MENU);
    assert(!s.over && s.score == 0u && s.cleared == 0u);
}

int main(void)
{
    chains();
    actions();
    return 0;
}
