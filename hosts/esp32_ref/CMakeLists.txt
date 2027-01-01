# The least a device with electronic paper needs, to prove that CartOS and its
# ports build without the firmware of a product, for the boards of eink_bsp:
#   idf.py --preview -DBOARD=metalio_eink4_plus -DIDF_TARGET=esp32s31 build
#   idf.py -DBOARD=generic_s3_spi_epd -DIDF_TARGET=esp32s3 build
# EINK_BSP_DIR is the component eink_bsp. Use one build directory (-B) a board,
# with -DSDKCONFIG=<build directory>/sdkconfig. A build for a real device comes
# from eink-firmware, which brings its partitions and its way back.
cmake_minimum_required(VERSION 3.22)
set(BOARD metalio_eink4_plus CACHE STRING "Directory below boards/ of eink_bsp")
set(EINK_BSP_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../eink-firmware/components/eink_bsp CACHE PATH "The component eink_bsp")
if(NOT EXISTS ${EINK_BSP_DIR}/boards/${BOARD}/board.cmake)
    message(FATAL_ERROR "No board ${BOARD} in ${EINK_BSP_DIR}")
endif()
set(BSP_BOARD ${BOARD})
set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults;${EINK_BSP_DIR}/boards/${BOARD}/sdkconfig.defaults")
set(EXTRA_COMPONENT_DIRS ../../ports/esp32 ../../ports/esp32_eink ${EINK_BSP_DIR})
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(BSP_BOARD ${BOARD}) # for when the requirements are gathered, which sees no variables
project(cartos_ref)
