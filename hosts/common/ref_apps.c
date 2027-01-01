#include "ref_apps.h"

#include "inkbook_reader_manifest.h"
#include "launcher_manifest.h"
#include "music_manifest.h"
#include "settings_manifest.h"

extern const cart_app_entry_t app_desktop;
extern const cart_app_entry_t app_inkbook_reader;
extern const cart_app_entry_t app_music;
extern const cart_app_entry_t app_settings;

/* The desktop does not list itself. */
static const cart_static_app_t apps[] = {
    {"inkbook_reader", inkbook_reader_name, &inkbook_reader_manifest, &app_inkbook_reader, true, inkbook_reader_icon},
    {"launcher", launcher_name, &launcher_manifest, &app_desktop, false, NULL},
    {"music", music_name, &music_manifest, &app_music, true, music_icon},
    {"settings", settings_name, &settings_manifest, &app_settings, true, settings_icon}
};

const cart_registry_t cart_ref_apps = {apps, 3u};
const cart_registry_t cart_ref_player_apps = {&apps[1], 3u};
