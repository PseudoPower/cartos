# LVGL, minimp3 and stb, pinned, for the desktop and for devices. Sets lvgl_src,
# CARTOS_MINIMP3_SRC, CARTOS_STB_TRUETYPE_DIR and CARTOS_STB_IMAGE_DIR.
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
include(FetchContent)
set(CARTOS_LVGL_DIR "" CACHE PATH "LVGL 9.5 source tree, downloaded when empty")
set(CARTOS_MINIMP3_DIR "" CACHE PATH "Directory with minimp3.h, downloaded when empty")
set(CARTOS_MINIZ_DIR "" CACHE PATH "Directory with miniz.c and miniz.h, for mod_ibreader; on the desktop that of inkbook when empty")
set(CARTOS_STB_DIR "" CACHE PATH "Optional directory containing stb_truetype.h and stb_image.h")

# ---- minimp3, CC0, one header ----
if(CARTOS_MINIMP3_DIR)
    set(CARTOS_MINIMP3_SRC ${CARTOS_MINIMP3_DIR})
else()
    FetchContent_Declare(cartos_minimp3
        URL https://raw.githubusercontent.com/lieff/minimp3/e73087afd1ffbdb66ae22598d419fee8ec667163/minimp3.h
        URL_HASH SHA256=7fa06966651dba06002c0f71a9adc395475b440b2b2e0e473b0c52fafeb359e6
        DOWNLOAD_NO_EXTRACT TRUE
    )
    FetchContent_MakeAvailable(cartos_minimp3)
    set(CARTOS_MINIMP3_SRC ${cartos_minimp3_SOURCE_DIR})
endif()
if(NOT EXISTS ${CARTOS_MINIMP3_SRC}/minimp3.h)
    message(FATAL_ERROR "No minimp3.h in '${CARTOS_MINIMP3_SRC}'")
endif()

# ---- LVGL v9.5.0, the version eink-firmware ships ----
if(CARTOS_LVGL_DIR)
    set(lvgl_src ${CARTOS_LVGL_DIR})
else()
    FetchContent_Declare(cartos_lvgl
        URL https://github.com/lvgl/lvgl/archive/85aa60d18b3d5e5588d7b247abf90198f07c8a63.tar.gz
        URL_HASH SHA256=b32747cf6568d86a5cb9d30f53970bec1c7a322cb624c4158d4b0e348324146b
        SOURCE_SUBDIR cartos-does-not-build-it-this-way
    )
    FetchContent_MakeAvailable(cartos_lvgl)
    set(lvgl_src ${cartos_lvgl_SOURCE_DIR})
endif()
if(NOT EXISTS ${lvgl_src}/src/lv_init.c)
    message(FATAL_ERROR "No LVGL sources in '${lvgl_src}'")
endif()

# ---- stb_truetype & stb_image, public domain single-header libraries ----
if(CARTOS_STB_DIR)
    set(CARTOS_STB_TRUETYPE_DIR ${CARTOS_STB_DIR})
    set(CARTOS_STB_IMAGE_DIR ${CARTOS_STB_DIR})
else()
    FetchContent_Declare(cartos_stb_truetype
        URL https://raw.githubusercontent.com/PseudoPower/ibreader/b0435689b0b50a2f8ac05aaa088e4821bffac994/third_party/stb_truetype.h
        URL_HASH SHA256=428cfe93520f2aed5e413a220b0db5bba5b17e2ebe5a64e4a8efa9eeeb67ec5f
        DOWNLOAD_NO_EXTRACT TRUE
    )
    FetchContent_Declare(cartos_stb_image
        URL https://raw.githubusercontent.com/PseudoPower/ibreader/b0435689b0b50a2f8ac05aaa088e4821bffac994/third_party/stb_image.h
        URL_HASH SHA256=dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020
        DOWNLOAD_NO_EXTRACT TRUE
    )
    FetchContent_MakeAvailable(cartos_stb_truetype cartos_stb_image)
    set(CARTOS_STB_TRUETYPE_DIR ${cartos_stb_truetype_SOURCE_DIR})
    set(CARTOS_STB_IMAGE_DIR ${cartos_stb_image_SOURCE_DIR})
endif()
if(NOT EXISTS ${CARTOS_STB_TRUETYPE_DIR}/stb_truetype.h)
    message(FATAL_ERROR "No stb_truetype.h in '${CARTOS_STB_TRUETYPE_DIR}'")
endif()
if(NOT EXISTS ${CARTOS_STB_IMAGE_DIR}/stb_image.h)
    message(FATAL_ERROR "No stb_image.h in '${CARTOS_STB_IMAGE_DIR}'")
endif()
