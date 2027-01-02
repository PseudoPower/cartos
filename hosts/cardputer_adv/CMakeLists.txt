# CartOS as a pocket music player on the M5Stack Cardputer ADV, with ESP-IDF 6.1:
#   idf.py build flash
# Downloads LVGL and minimp3 as the desktop build does. CARTOS_LVGL_DIR and
# CARTOS_MINIMP3_DIR (-D) use local trees instead.
cmake_minimum_required(VERSION 3.22)

# Cards over 32 GB come as exFAT, which ESP-IDF's FatFs can read but has switched
# off without an option. A copy in the build directory gets it switched on and,
# as a component of the project, takes the place of the original.
set(fatfs ${CMAKE_BINARY_DIR}/fatfs_exfat/fatfs)
file(COPY $ENV{IDF_PATH}/components/fatfs/ DESTINATION ${fatfs} PATTERN "test_apps" EXCLUDE PATTERN "host_test" EXCLUDE)
file(READ $ENV{IDF_PATH}/components/fatfs/src/ffconf.h conf)
string(REGEX REPLACE "(#define FF_FS_EXFAT[ \t]+)0" "\\11" exfat_conf "${conf}")
if(exfat_conf STREQUAL conf)
    message(FATAL_ERROR "ffconf.h of this ESP-IDF has changed: cannot switch on exFAT")
endif()
file(CONFIGURE OUTPUT ${fatfs}/src/ffconf.h CONTENT "${exfat_conf}" @ONLY)

set(EXTRA_COMPONENT_DIRS ../../ports/esp32 ../../ports/esp32_usb_disk ${fatfs})
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(cartos_player)
