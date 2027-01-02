# The reference applications, built from abi/ and sdk/ alone.
cartos_add_app(app_starsand starsand/starsand.c starsand/sand.c)
cartos_add_manifests(starsand_manifest starsand/starsand.json)
# For a card only. The native build checks that it compiles everywhere.
cartos_add_app(app_stopwatch stopwatch/stopwatch.c)
if(CARTOS_RISCV_CC)
    cartos_add_cart(starsand_cart OUTPUT_DIR ${CMAKE_BINARY_DIR}/carts OUTPUT_NAME starsand
        ENTRY app_starsand MANIFEST starsand/starsand.json SOURCES starsand/starsand.c starsand/sand.c)
    cartos_add_cart(stopwatch_cart OUTPUT_DIR ${CMAKE_BINARY_DIR}/carts OUTPUT_NAME stopwatch
        ENTRY app_stopwatch MANIFEST stopwatch/stopwatch.json SOURCES stopwatch/stopwatch.c)
endif()
if(CARTOS_BUILD_HEADLESS)
    return()
endif()

cartos_add_app(app_launcher_ref launcher/launcher.c)
cartos_add_app(app_inkbook_reader inkbook_reader/inkbook_reader.c)
cartos_add_app(app_music music/music.c)
cartos_add_app(app_settings settings/settings.c settings/wifi_page.c settings/keys_page.c)
cartos_add_app(app_disk disk/disk.c)
cartos_add_app(app_weread weread/weread.c)
cartos_add_manifests(cartos_ref_manifests
    launcher/launcher.json inkbook_reader/inkbook_reader.json music/music.json settings/settings.json
    disk/disk.json weread/weread.json)

# One table of all of them, for the host and the tests.
add_library(cartos_ref_apps STATIC ../hosts/common/ref_apps.c ../hosts/common/ref_weread_apps.c)
target_include_directories(cartos_ref_apps PUBLIC ../hosts/common)
target_link_libraries(cartos_ref_apps PUBLIC
    app_launcher_ref app_inkbook_reader app_music app_settings app_disk app_weread cartos_ref_manifests cartos_native_runtime)
cartos_apply_strict_warnings(cartos_ref_apps)

if(CARTOS_RISCV_CC)
    cartos_add_cart(launcher_cart OUTPUT_DIR ${CMAKE_BINARY_DIR}/carts OUTPUT_NAME launcher
        ENTRY app_desktop MANIFEST launcher/launcher.json
        SOURCES launcher/launcher.c)
    cartos_add_cart(inkbook_reader_cart OUTPUT_DIR ${CMAKE_BINARY_DIR}/carts OUTPUT_NAME inkbook_reader
        ENTRY app_inkbook_reader MANIFEST inkbook_reader/inkbook_reader.json
        SOURCES inkbook_reader/inkbook_reader.c)
    cartos_add_cart(music_cart OUTPUT_DIR ${CMAKE_BINARY_DIR}/carts OUTPUT_NAME music
        ENTRY app_music MANIFEST music/music.json SOURCES music/music.c)
    cartos_add_cart(settings_cart OUTPUT_DIR ${CMAKE_BINARY_DIR}/carts OUTPUT_NAME settings
        ENTRY app_settings MANIFEST settings/settings.json SOURCES settings/settings.c settings/wifi_page.c settings/keys_page.c)
endif()
