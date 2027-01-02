idf_component_register(SRCS main.c adv_lcd.c adv_keyboard.c adv_audio.c adv_sd.c adv_store.c adv_power.c
    PRIV_REQUIRES cartos esp32 esp_lcd esp_driver_spi esp_driver_gpio esp_driver_i2c esp_driver_i2s esp_driver_ledc
        esp_driver_sdspi esp_driver_usb_serial_jtag esp_adc esp_hal_usb esp_hw_support fatfs sdmmc esp32_usb_disk esp_timer nvs_flash)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror -Wshadow -Wconversion)
# idf.py -DADV_MIRROR=1 build: keeps a copy of the picture that the serial key P
# prints, for looking at the screen from afar.
if(ADV_MIRROR)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE ADV_MIRROR=1)
endif()
