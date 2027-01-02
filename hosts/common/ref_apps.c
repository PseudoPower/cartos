#include "ref_apps.h"

#include "disk_manifest.h"
#include "inkbook_reader_manifest.h"
#include "launcher_manifest.h"
#include "music_manifest.h"
#include "settings_manifest.h"

extern const cart_app_entry_t app_desktop;
extern const cart_app_entry_t app_disk;
extern const cart_app_entry_t app_inkbook_reader;
extern const cart_app_entry_t app_music;
extern const cart_app_entry_t app_settings;

/* The desktop does not list itself. */
static const cart_static_app_t apps[] = {
    {"inkbook_reader", inkbook_reader_name, &inkbook_reader_manifest, &app_inkbook_reader, true, inkbook_reader_icon, &inkbook_reader_scenes},
    {"launcher", launcher_name, &launcher_manifest, &app_desktop, false, NULL, NULL},
    {"music", music_name, &music_manifest, &app_music, true, music_icon, NULL},
    {"settings", settings_name, &settings_manifest, &app_settings, true, settings_icon, NULL},
    {"disk", disk_name, &disk_manifest, &app_disk, true, disk_icon, NULL}
};

const cart_registry_t cart_ref_apps = {apps, 3u};
const cart_registry_t cart_ref_player_apps = {&apps[1], 3u};
const cart_registry_t cart_ref_player_disk_apps = {&apps[1], 4u};
const cart_registry_t cart_ref_wifi_apps = {apps, 4u};
