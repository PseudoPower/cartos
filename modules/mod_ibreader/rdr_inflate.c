/* Only the decompressor of miniz, under names of its own: ROMs of the ESP32
 * family carry another version of it. */
#define MINIZ_NO_STDIO
#define MINIZ_NO_TIME
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ZLIB_APIS
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#define MINIZ_NO_MALLOC
#include "rdr_inflate.h"
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include CARTOS_MINIZ_C
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
