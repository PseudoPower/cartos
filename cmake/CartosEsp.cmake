# CartOS as one ESP-IDF component, for the CMakeLists.txt of that component:
#   include(.../cmake/CartosEsp.cmake)
#   cartos_esp_component(MODULES mod_audio ... APPS launcher ... [SRCS more.c])
# Always there: Core, the runtimes, ui_lvgl, the catalogue, timer, settings and
# keys.
# An outline font (mod_font) is a module like others; without it a few empty
# functions take its place. LVGL comes along, downloaded unless CARTOS_LVGL_DIR
# is given; so do minimp3 for mod_audio, stb headers for mod_font/mod_ibreader
# (unless CARTOS_STB_DIR is given), and the interpreter for .cart files.
# mod_ibreader also wants the components ibreader and inkbook in the project, and
# mod_weread the component libweread with CONFIG_WR_WITH_IKB.
get_filename_component(cartos_root ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)

macro(cartos_esp_component)
    cmake_parse_arguments(CE "" "" "MODULES;APPS;SRCS" ${ARGN})
    set(ce_modules mod_catalog mod_keys mod_settings mod_timer ui_surface ui_lvgl ${CE_MODULES})
    set(ce_srcs ${CE_SRCS})
    set(ce_incs abi/include core/include modules/include modules/mod_font modules/ui_lvgl/conf modules/ui_lvgl/font
        runtime/native runtime/static_loader runtime/cart_loader runtime/runners/rv32vm profiles hosts/common)
    set(ce_dirs core/src runtime/native runtime/static_loader runtime/cart_loader runtime/runners/rv32vm profiles
        modules/ui_lvgl/font sdk/catalog sdk/file_picker sdk/ui_builder sdk/reader_ui)
    foreach(m IN LISTS ce_modules)
        list(APPEND ce_dirs modules/${m})
        list(APPEND ce_incs modules/${m})
    endforeach()
    foreach(a IN LISTS CE_APPS)
        list(APPEND ce_dirs apps/${a})
    endforeach()
    foreach(d IN LISTS ce_dirs)
        file(GLOB ce_found ${cartos_root}/${d}/*.c)
        list(APPEND ce_srcs ${ce_found})
    endforeach()
    if(NOT "mod_font" IN_LIST ce_modules)
        list(APPEND ce_srcs ${cartos_root}/hosts/common/font_none.c)
    endif()
    list(TRANSFORM ce_incs PREPEND ${cartos_root}/)
    list(REMOVE_DUPLICATES ce_incs)
    set(ce_requires "")
    if("mod_ibreader" IN_LIST ce_modules)
        set(ce_requires ibreader)
    endif()
    if("mod_weread" IN_LIST ce_modules)
        list(APPEND ce_requires libweread)
    endif()
    idf_component_register(SRCS ${ce_srcs} INCLUDE_DIRS ${ce_incs} REQUIRES ${ce_requires}
        PRIV_INCLUDE_DIRS ${cartos_root}/core/src ${cartos_root}/sdk/catalog/include
            ${cartos_root}/sdk/file_picker/include ${cartos_root}/sdk/ui_builder/include ${cartos_root}/sdk/reader_ui/include)

    include(${cartos_root}/cmake/CartosFetch.cmake)
    file(GLOB_RECURSE ce_lvgl ${lvgl_src}/src/*.c)
    add_library(lvgl STATIC ${ce_lvgl})
    target_include_directories(lvgl SYSTEM PUBLIC ${lvgl_src} ${cartos_root}/modules/ui_lvgl/conf)
    target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE LV_KCONFIG_IGNORE CARTOS_PIXEL_FONT)
    target_compile_options(lvgl PRIVATE -w)
    target_include_directories(${COMPONENT_LIB} SYSTEM PRIVATE ${CARTOS_MINIMP3_SRC})
    if("mod_font" IN_LIST ce_modules)
        if(NOT EXISTS ${CARTOS_STB_TRUETYPE_DIR}/stb_truetype.h)
            message(FATAL_ERROR "mod_font needs stb_truetype.h in '${CARTOS_STB_TRUETYPE_DIR}'")
        endif()
        target_include_directories(${COMPONENT_LIB} SYSTEM PRIVATE ${CARTOS_STB_TRUETYPE_DIR})
    endif()
    if("mod_ibreader" IN_LIST ce_modules)
        if(NOT EXISTS ${CARTOS_MINIZ_DIR}/miniz.c)
            message(FATAL_ERROR "mod_ibreader needs miniz.c in CARTOS_MINIZ_DIR, got '${CARTOS_MINIZ_DIR}'")
        endif()
        if(NOT EXISTS ${CARTOS_STB_IMAGE_DIR}/stb_image.h)
            message(FATAL_ERROR "mod_ibreader needs stb_image.h in '${CARTOS_STB_IMAGE_DIR}'")
        endif()
        target_include_directories(${COMPONENT_LIB} SYSTEM PRIVATE ${CARTOS_STB_IMAGE_DIR})
        # The ROM has another miniz.h, and it comes first otherwise.
        target_compile_definitions(${COMPONENT_LIB} PRIVATE
            CARTOS_MINIZ_H="${CARTOS_MINIZ_DIR}/miniz.h" CARTOS_MINIZ_C="${CARTOS_MINIZ_DIR}/miniz.c")
    endif()
    # They call each other: LVGL takes its heap from ui_lvgl.
    target_link_libraries(${COMPONENT_LIB} PUBLIC lvgl)
    target_link_libraries(lvgl PRIVATE ${COMPONENT_LIB})

    include(${cartos_root}/cmake/CartosVm.cmake)
    target_link_libraries(${COMPONENT_LIB} PUBLIC cartvm)

    set(ce_out ${CMAKE_CURRENT_BINARY_DIR}/manifests)
    idf_build_get_property(ce_python PYTHON)
    foreach(a IN LISTS CE_APPS)
        file(GLOB ce_icons ${cartos_root}/apps/${a}/*.png)
        add_custom_command(OUTPUT ${ce_out}/${a}_manifest.c ${ce_out}/${a}_manifest.h
            COMMAND ${ce_python} ${cartos_root}/tools/cart_manifest_gen.py ${cartos_root}/apps/${a}/${a}.json
                --arch native --symbol ${a} --out-dir ${ce_out}
            DEPENDS ${cartos_root}/apps/${a}/${a}.json ${ce_icons} ${cartos_root}/tools/cart_manifest_gen.py VERBATIM)
        target_sources(${COMPONENT_LIB} PRIVATE ${ce_out}/${a}_manifest.c ${ce_out}/${a}_manifest.h)
    endforeach()
    target_include_directories(${COMPONENT_LIB} PUBLIC ${ce_out})
endmacro()
