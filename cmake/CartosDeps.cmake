# External sources of the desktop build, pinned. Nothing is copied into this
# repository. Point CARTOS_LVGL_DIR, CARTOS_IBREADER_DIR, CARTOS_MINIMP3_DIR
# and CARTOS_STB_DIR at local trees to work offline or against a change of your own.
if(CMAKE_VERSION VERSION_LESS 3.18)
    message(FATAL_ERROR "The desktop build needs CMake 3.18. CARTOS_BUILD_HEADLESS works with 3.16.")
endif()
include(FetchContent)

set(CARTOS_IBREADER_DIR "" CACHE PATH "ibreader source tree with its inkbook submodule, downloaded when empty")

include(${CMAKE_CURRENT_LIST_DIR}/CartosFetch.cmake)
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
        GIT_TAG e95513c2195b95d9b3733295947977f628e10b35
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
if(TARGET ikb_epub_third_party)
    set_target_properties(ikb_epub_third_party PROPERTIES C_EXTENSIONS ON) # ftello/fseeko in miniz.c on Linux
endif()
if(CARTOS_SAN_FLAGS)
    target_link_options(ikb INTERFACE ${CARTOS_SAN_FLAGS}) # for its tools
endif()
set(CARTOS_IBREADER_SRC ${ibreader_src})
if(NOT CARTOS_MINIZ_DIR)
    set(CARTOS_MINIZ_DIR ${ibreader_src}/external/inkbook/third_party)
endif()

# ---- libweread, with the inkbook of ibreader ----
# Its repository is not public, so it is never fetched: without a tree there is
# no WeRead. Wants curl and zlib of the system.
set(CARTOS_WEREAD_DIR "" CACHE PATH "libweread source tree, the directory with its CMakeLists.txt; empty = without WeRead")
set(CARTOS_WITH_WEREAD OFF)
if(CARTOS_WEREAD_DIR)
    set(CARTOS_WITH_WEREAD ON)
    set(WEREAD_BUILD_CLI OFF)
    set(WEREAD_BUILD_TESTS OFF)
    set(WR_WITH_IKB ON)
    add_subdirectory(${CARTOS_WEREAD_DIR} ${CMAKE_BINARY_DIR}/_deps/weread-build EXCLUDE_FROM_ALL)
    foreach(t weread weread_posix)
        target_compile_options(${t} PRIVATE ${CARTOS_SAN_FLAGS} -Wno-error)
        get_target_property(inc ${t} INTERFACE_INCLUDE_DIRECTORIES)
        set_target_properties(${t} PROPERTIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${inc}")
    endforeach()
endif()
