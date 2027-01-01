idf_component_register(SRCS cart_esp32.c cart_esp32_files.c INCLUDE_DIRS . REQUIRES cartos PRIV_REQUIRES esp_timer vfs)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror -Wshadow -Wconversion)
if(CONFIG_IDF_TARGET_ARCH_RISCV) # the headers of ESP-IDF itself
    target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-sign-conversion)
endif()
