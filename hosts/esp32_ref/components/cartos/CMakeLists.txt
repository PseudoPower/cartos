include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/CartosEsp.cmake)
cartos_esp_component(APPS launcher settings SRCS ${cartos_root}/hosts/common/paper_keys.c)
