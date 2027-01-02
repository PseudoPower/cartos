# Interfaces a port implements for modules. Headers only.
add_library(cartos_module_api INTERFACE)
target_include_directories(cartos_module_api INTERFACE include)
target_link_libraries(cartos_module_api INTERFACE cartos_abi)

add_library(cartos_ui_surface STATIC ui_surface/ui_surface.c)
target_include_directories(cartos_ui_surface PUBLIC ui_surface)
target_link_libraries(cartos_ui_surface PUBLIC cartos_core)
cartos_apply_strict_warnings(cartos_ui_surface)

add_library(cartos_mod_catalog STATIC mod_catalog/mod_catalog.c)
target_include_directories(cartos_mod_catalog PUBLIC mod_catalog)
target_link_libraries(cartos_mod_catalog PUBLIC cartos_cart_loader)
cartos_apply_strict_warnings(cartos_mod_catalog)

add_library(cartos_mod_timer STATIC mod_timer/mod_timer.c)
target_include_directories(cartos_mod_timer PUBLIC mod_timer)
target_link_libraries(cartos_mod_timer PUBLIC cartos_core)
cartos_apply_strict_warnings(cartos_mod_timer)

add_library(cartos_mod_files STATIC mod_files/mod_files.c)
target_include_directories(cartos_mod_files PUBLIC mod_files)
target_link_libraries(cartos_mod_files PUBLIC cartos_core cartos_module_api)
cartos_apply_strict_warnings(cartos_mod_files)

add_library(cartos_mod_settings STATIC mod_settings/mod_settings.c)
target_include_directories(cartos_mod_settings PUBLIC mod_settings)
target_link_libraries(cartos_mod_settings PUBLIC cartos_core)
cartos_apply_strict_warnings(cartos_mod_settings)

add_library(cartos_mod_keys STATIC mod_keys/mod_keys.c)
target_include_directories(cartos_mod_keys PUBLIC mod_keys)
target_link_libraries(cartos_mod_keys PUBLIC cartos_core cartos_module_api)
cartos_apply_strict_warnings(cartos_mod_keys)
# The keys of the devices there are. Constants, so that a computer can test them.
add_library(cartos_key_tables STATIC ../hosts/common/paper_keys.c ../hosts/common/cardputer_keys.c)
target_include_directories(cartos_key_tables PUBLIC ../hosts/common)
target_link_libraries(cartos_key_tables PUBLIC cartos_mod_keys)
cartos_apply_strict_warnings(cartos_key_tables)

add_library(cartos_mod_power STATIC mod_power/mod_power.c)
target_include_directories(cartos_mod_power PUBLIC mod_power)
target_link_libraries(cartos_mod_power PUBLIC cartos_core)
cartos_apply_strict_warnings(cartos_mod_power)

add_library(cartos_mod_disk STATIC mod_disk/mod_disk.c)
target_include_directories(cartos_mod_disk PUBLIC mod_disk)
target_link_libraries(cartos_mod_disk PUBLIC cartos_core)
cartos_apply_strict_warnings(cartos_mod_disk)

add_library(cartos_mod_wifi STATIC mod_wifi/mod_wifi.c)
target_include_directories(cartos_mod_wifi PUBLIC mod_wifi)
target_link_libraries(cartos_mod_wifi PUBLIC cartos_core)
cartos_apply_strict_warnings(cartos_mod_wifi)

if(NOT CARTOS_BUILD_HEADLESS)
    add_library(cartos_mod_audio STATIC mod_audio/mod_audio.c mod_audio/decoder.c mod_audio/wav.c
        mod_audio/mp3.c mod_audio/mp3_dec.c)
    set_source_files_properties(mod_audio/mp3_dec.c PROPERTIES COMPILE_OPTIONS
        "-Wno-frame-larger-than;-Wno-conversion;-Wno-sign-conversion;-Wno-shadow")
    target_include_directories(cartos_mod_audio PUBLIC mod_audio)
    target_include_directories(cartos_mod_audio SYSTEM PRIVATE ${CARTOS_MINIMP3_SRC})
    target_link_libraries(cartos_mod_audio PUBLIC cartos_core cartos_module_api)
    cartos_apply_strict_warnings(cartos_mod_audio)

    add_library(cartos_mod_font STATIC mod_font/cart_font.c mod_font/font_stb.c)
    set_source_files_properties(mod_font/font_stb.c PROPERTIES COMPILE_OPTIONS -Wno-frame-larger-than)
    target_include_directories(cartos_mod_font PUBLIC mod_font)
    target_include_directories(cartos_mod_font SYSTEM PRIVATE ${CARTOS_STB_TRUETYPE_DIR})
    target_link_libraries(cartos_mod_font PUBLIC cartos_core m)
    cartos_apply_strict_warnings(cartos_mod_font)

    add_library(cartos_ui_lvgl STATIC
        ui_lvgl/cart_ui_lvgl.c ui_lvgl/uil_surface.c ui_lvgl/uil_font.c ui_lvgl/uil_visual.c ui_lvgl/uil_input.c)
    target_include_directories(cartos_ui_lvgl PUBLIC ui_lvgl)
    target_link_libraries(cartos_ui_lvgl PUBLIC cartos_ui_surface cartos_module_api cartos_mod_font lvgl)
    # LVGL calls back into this for its heap, so it is part of that library.
    target_sources(lvgl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/ui_lvgl/uil_mem.c)
    target_include_directories(lvgl PUBLIC ui_lvgl)
    target_link_libraries(lvgl PUBLIC cartos_core)
    cartos_apply_strict_warnings(cartos_ui_lvgl)

    add_library(cartos_pixel_font STATIC ui_lvgl/font/cart_pixel_12.c)
    target_include_directories(cartos_pixel_font PUBLIC ui_lvgl/font)
    target_link_libraries(cartos_pixel_font PUBLIC lvgl)
    cartos_apply_strict_warnings(cartos_pixel_font)

    add_library(cartos_mod_ibreader STATIC
        mod_ibreader/mod_ibreader.c mod_ibreader/rdr_doc.c mod_ibreader/rdr_font.c mod_ibreader/rdr_image.c
        mod_ibreader/rdr_epub.c mod_ibreader/rdr_html.c mod_ibreader/rdr_css.c mod_ibreader/rdr_xml.c
        mod_ibreader/rdr_zip.c mod_ibreader/rdr_inflate.c mod_ibreader/rdr_shelf.c
        mod_ibreader/rdr_place.c mod_ibreader/rdr_marks.c mod_ibreader/rdr_paint.c
        mod_ibreader/rdr_dict.c mod_ibreader/rdr_words.c mod_ibreader/rdr_remote.c)
    set_source_files_properties(mod_ibreader/rdr_image.c mod_ibreader/rdr_inflate.c PROPERTIES COMPILE_OPTIONS -Wno-frame-larger-than)
    target_include_directories(cartos_mod_ibreader PUBLIC mod_ibreader)
    target_include_directories(cartos_mod_ibreader SYSTEM PRIVATE ${CARTOS_STB_IMAGE_DIR} ${CARTOS_MINIZ_DIR})
    target_link_libraries(cartos_mod_ibreader
        PUBLIC cartos_core cartos_module_api cartos_mod_font PRIVATE ibreader::reader)
    cartos_apply_strict_warnings(cartos_mod_ibreader)

    if(CARTOS_WITH_WEREAD)
        add_library(cartos_mod_weread STATIC mod_weread/mod_weread.c mod_weread/wk_notes.c mod_weread/wk_ready.c)
        target_include_directories(cartos_mod_weread PUBLIC mod_weread)
        target_link_libraries(cartos_mod_weread PUBLIC cartos_core cartos_module_api weread)
        cartos_apply_strict_warnings(cartos_mod_weread)
    endif()
endif()
