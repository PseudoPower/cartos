/* make_music DIR: a small collection for the player. DIR and DIR/夜曲 exist. */
#include "mp3_gen.h"

#include <stdio.h>
#include <string.h>

static uint8_t data[1024u * 1024u];

static int put(const char *dir, const char *name, const gen_mp3_t *g)
{
    static char path[1024];
    const int n = snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = n > 0 && (size_t)n < sizeof(path) ? fopen(path, "wb") : NULL;
    if (!f) return 0;
    size_t size = 5000u;
    if (g) size = gen_mp3(g, data, sizeof(data));
    else memset(data, 'x', size); /* not music at all */
    const int ok = fwrite(data, 1u, size, f) == size;
    return fclose(f) == 0 && ok;
}

int main(int argc, char **argv)
{
    if (argc != 2) return 1;
    const gen_mp3_t cbr = {.rate = 44100u, .channels = 2u, .frames = 230u, .loud_from = 0u, .loud_to = 115u,
                           .kbps = 128u, .index = GEN_NO_INDEX, .id3v2 = 2000u}; /* 6 s */
    const gen_mp3_t vbr = {.rate = 48000u, .channels = 2u, .frames = 500u, .loud_from = 100u, .loud_to = 400u,
                           .kbps = 64u, .kbps_loud = 192u, .index = GEN_XING, .reservoir = true}; /* 12 s */
    const gen_mp3_t mono = {.rate = 22050u, .channels = 1u, .frames = 230u, .loud_from = 50u, .loud_to = 150u,
                            .kbps = 48u, .index = GEN_XING, .id3v1 = true}; /* 6 s */
    const gen_mp3_t loud = {.rate = 48000u, .channels = 2u, .frames = 1250u, .loud_from = 0u, .loud_to = 1250u,
                            .kbps = 256u, .index = GEN_XING}; /* 30 s */
    const int ok = put(argv[1], "1 晨光.mp3", &cbr) && put(argv[1], "2 长街.mp3", &vbr) &&
                   put(argv[1], "3 坏了.mp3", NULL) && put(argv[1], "4 旧唱片.mp3", &mono) &&
                   put(argv[1], "10 远山.mp3", &loud) && put(argv[1], "11 归途.MP3", &cbr) &&
                   put(argv[1], "._1 晨光.mp3", NULL) && put(argv[1], "夜曲/雨.mp3", &mono) &&
                   put(argv[1], "夜曲/灯火.mp3", &cbr);
    return ok ? 0 : 1;
}
