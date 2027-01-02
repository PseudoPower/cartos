#ifndef CARTOS_REF_APPS_H
#define CARTOS_REF_APPS_H

/* Host side: launcher, inkbook_reader and music as built-in applications. */
#include "cart_registry.h"

extern const cart_registry_t cart_ref_apps;
extern const cart_registry_t cart_ref_weread_apps; /* and weread, where there is that service */
extern const cart_registry_t cart_ref_weread_keys_apps; /* and settings */
extern const cart_registry_t cart_ref_player_apps; /* launcher, music and settings */
extern const cart_registry_t cart_ref_wifi_apps;   /* all these on a reading device */
extern const cart_registry_t cart_ref_player_disk_apps; /* and disk, for what can be a USB drive */

#endif /* CARTOS_REF_APPS_H */
