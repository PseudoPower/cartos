#ifndef CARTOS_ESP32_FILES_H
#define CARTOS_ESP32_FILES_H

/* Files below one directory of a mounted FAT volume, which has no links.
 * Absolute paths, "..", and what FAT takes for a separator are refused. A file
 * belongs to one task at a time. Needs no FreeRTOS, so a computer can test it. */
#include "cart_dir.h"
#include "cart_file.h"
#include "cart_guard.h"
#include "cart_store.h"

#include <stdatomic.h>
#include <time.h>

#define CART_ESP32_FILES_OPEN 8u

typedef struct {
    atomic_bool taken;
    int         fd;   /* -1 = put aside */
    char       *path;
    uint32_t    size;
    time_t      mtime;
    bool        fresh; /* being written */
} cart_esp32_open_t;

typedef struct {
    const char *root; /* borrowed, may change while nothing is open. NULL = no card */
    cart_guard_t guard;
    uint32_t    slowest_us; /* longest read so far */
    uint32_t    reading_us; /* all reads, wraps around */
    cart_esp32_open_t open[CART_ESP32_FILES_OPEN];
} cart_esp32_files_t; /* all zero to start with */

cart_file_api_t cart_esp32_files_interface(cart_esp32_files_t *f);
cart_dir_api_t  cart_esp32_dirs_interface(cart_esp32_files_t *f);
cart_store_api_t cart_esp32_store_interface(cart_esp32_files_t *f);

/* Closes the files below the modules, so that the volume can go to sleep. The
 * next read opens its file again and fails if that has changed or gone. Nothing
 * may read meanwhile. */
void cart_esp32_files_suspend(cart_esp32_files_t *f);

#endif /* CARTOS_ESP32_FILES_H */
