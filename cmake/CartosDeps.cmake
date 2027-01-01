# External sources of the desktop build, pinned. Nothing is copied into this
# repository. Point CARTOS_LVGL_DIR, CARTOS_IBREADER_DIR and CARTOS_MINIMP3_DIR
# at local trees to work offline or against a change of your own.
if(CMAKE_VERSION VERSION_LESS 3.18)
    message(FATAL_ERROR "The desktop build needs CMake 3.18. CARTOS_BUILD_HEADLESS works with 3.16.")
endif()
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
include(FetchContent)

set(CARTOS_LVGL_DIR "" CACHE PATH "LVGL 9.5 source tree, downloaded when empty")
set(CARTOS_IBREADER_DIR "" CACHE PATH "ibreader source tree with its inkbook submodule, downloaded when empty")

set(CARTOS_MINIMP3_DIR "" CACHE PATH "Directory with minimp3.h, downloaded when empty")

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
# Its own CMake files want C++ and build demos. The C sources are all we need;
# what lv_conf.h switches off compiles to nothing.
file(GLOB_RECURSE lvgl_sources ${lvgl_src}/src/*.c)
add_library(lvgl STATIC ${lvgl_sources})
set_target_properties(lvgl PROPERTIES C_EXTENSIONS ON) # strnlen() on Linux
target_include_directories(lvgl SYSTEM PUBLIC ${lvgl_src} ${CMAKE_CURRENT_SOURCE_DIR}/modules/ui_lvgl/conf)
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE)
target_compile_options(lvgl PRIVATE -w ${CARTOS_SAN_FLAGS})
if(CARTOS_SAN_FLAGS MATCHES "undefined" AND CMAKE_C_COMPILER_ID MATCHES "Clang")
    target_compile_options(lvgl PRIVATE -fno-sanitize=function) # its lists call destructors that way
endif()

# ---- ibreader, with inkbook as its submodule ----
# Their own frame limit does not hold in instrumented code; this switches it off.
set(IBR_SANITIZE OFF)
if(CARTOS_SAN_FLAGS)
    set(IBR_SANITIZE ON)
endif()
set(IBR_SANITIZE ${IBR_SANITIZE} CACHE BOOL "" FORCE)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(IBR_BUILD_APPS OFF)
set(IBR_BUILD_TESTS OFF)
set(IKB_BUILD_TOOLS ON) # txt2ikb makes the test books, built only when something needs it
set(IKB_BUILD_TESTS OFF)
if(CARTOS_IBREADER_DIR)
    set(ibreader_src ${CARTOS_IBREADER_DIR})
    add_subdirectory(${ibreader_src} ${CMAKE_BINARY_DIR}/_deps/ibreader-build EXCLUDE_FROM_ALL)
else()
    FetchContent_Declare(cartos_ibreader
        GIT_REPOSITORY https://github.com/PseudoPower/ibreader.git
        GIT_TAG bf5bbbaea97fbe8496b90443897743c9399c7568
        SOURCE_SUBDIR cartos-adds-it-below
    )
    FetchContent_MakeAvailable(cartos_ibreader)
    set(ibreader_src ${cartos_ibreader_SOURCE_DIR})
    add_subdirectory(${ibreader_src} ${CMAKE_BINARY_DIR}/_deps/ibreader-build EXCLUDE_FROM_ALL)
endif()
foreach(t reader ikb)
    target_compile_options(${t} PRIVATE ${CARTOS_SAN_FLAGS})
    get_target_property(inc ${t} INTERFACE_INCLUDE_DIRECTORIES)
    set_target_properties(${t} PROPERTIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${inc}")
endforeach()
# Their -Werror is for their compilers, not for whichever builds CartOS.
foreach(t reader ikb ikb_port txt2ikb)
    if(TARGET ${t})
        target_compile_options(${t} PRIVATE -Wno-error)
    endif()
endforeach()
if(CARTOS_SAN_FLAGS)
    target_link_options(ikb INTERFACE ${CARTOS_SAN_FLAGS}) # for its tools
endif()
set(CARTOS_IBREADER_SRC ${ibreader_src})
