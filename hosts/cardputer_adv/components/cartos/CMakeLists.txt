# The parts of CartOS a player needs. No books and no outline fonts.
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/CartosEsp.cmake)
cartos_esp_component(
    MODULES mod_audio mod_disk mod_library mod_power
    APPS launcher music settings disk inkbook_reader
    SRCS ${cartos_root}/hosts/common/ref_apps.c)
