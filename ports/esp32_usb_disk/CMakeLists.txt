# The card as a USB drive, on TinyUSB itself: the wrapper esp_tinyusb answers a
# write before the card has taken it, so the computer never hears of a failure.
idf_component_register(SRCS usb_disk.c INCLUDE_DIRS . REQUIRES sdmmc PRIV_REQUIRES esp_hw_support esp_timer soc)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror -Wshadow)
idf_component_get_property(tinyusb espressif__tinyusb COMPONENT_LIB)
target_include_directories(${tinyusb} PRIVATE ${COMPONENT_DIR}) # tusb_config.h
