idf_component_register(SRCS main.c PRIV_REQUIRES cartos esp32 esp32_eink eink_bsp esp_timer)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror -Wshadow -Wconversion)
if(CONFIG_IDF_TARGET_ARCH_RISCV) # the headers of ESP-IDF itself
    target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-sign-conversion)
endif()
