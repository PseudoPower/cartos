#ifndef CARTOS_HOST_MAIN_H
#define CARTOS_HOST_MAIN_H

#include "cart_registry.h"

/* Exit codes, also documented in docs/m3-plan.md 5.5. */
enum {
    EXIT_FINE = 0, EXIT_USAGE = 1, EXIT_PREFLIGHT = 2, EXIT_LOAD = 3, EXIT_FAULT = 4,
    EXIT_NO_DESKTOP = 5, EXIT_REPLAY = 6
};

typedef struct {
    const cart_registry_t *apps;
    const cart_registry_t *player_apps; /* with --player, NULL = not offered */
    const cart_registry_t *disk_apps;   /* with --player --disk */
    const cart_registry_t *weread_apps; /* with --weread */
    const cart_registry_t *weread_keys_apps; /* with --weread --keys */
    const cart_registry_t *wifi_apps;   /* with --wifi or --keys */
    const char            *home;
    const char            *reader;    /* opens what --open names */
    size_t                 max_alloc; /* tests, 0 = no limit */
} host_product_t;

int cartos_host_main(int argc, char **argv, const host_product_t *product);

#endif /* CARTOS_HOST_MAIN_H */
