# The desktop host: everything behind the window is in the library, so that
# scripts and tests run the same thing.
add_library(cartos_desk STATIC desk.c replay.c host_main.c pretend_wifi.c)
target_include_directories(cartos_desk PUBLIC .)
target_compile_definitions(cartos_desk PRIVATE _POSIX_C_SOURCE=200809L _DARWIN_C_SOURCE)
target_link_libraries(cartos_desk PUBLIC
    cartos_native_runtime cartos_mod_catalog cartos_ui_lvgl cartos_mod_font cartos_mod_ibreader
    cartos_mod_audio cartos_mod_disk cartos_mod_wifi cartos_mod_files cartos_key_tables cartos_mod_power cartos_mod_settings cartos_pixel_font cartos_mod_timer cartos_profiles cartos_port_posix cartos_port_sim cartos_port_panel)
cartos_apply_strict_warnings(cartos_desk)
if(CARTOS_WITH_VM)
    target_compile_definitions(cartos_desk PUBLIC CARTOS_WITH_VM=1)
    target_link_libraries(cartos_desk PUBLIC cartos_rv32vm_runner)
endif()
if(CARTOS_WITH_WEREAD)
    find_package(ZLIB REQUIRED)
    target_sources(cartos_desk PRIVATE pretend_weread.c)
    target_compile_definitions(cartos_desk PUBLIC CARTOS_WITH_WEREAD=1)
    target_link_libraries(cartos_desk PUBLIC cartos_mod_weread PRIVATE weread_posix ZLIB::ZLIB)
endif()
if(CARTOS_SAN_FLAGS)
    target_compile_definitions(cartos_desk PUBLIC CARTOS_SANITIZED=1)
endif()
if(CARTOS_WITH_SDL)
    target_sources(cartos_desk PRIVATE window.c)
    target_compile_definitions(cartos_desk PRIVATE CARTOS_WITH_SDL=1)
    target_link_libraries(cartos_desk PUBLIC cartos_port_sdl)
endif()
# Runs on the main thread of a computer only, never on a device's small stack.
target_compile_options(cartos_desk PRIVATE -Wno-frame-larger-than)

add_executable(cartos-host main.c)
target_link_libraries(cartos-host PRIVATE cartos_desk cartos_ref_apps)
cartos_apply_strict_warnings(cartos-host)
