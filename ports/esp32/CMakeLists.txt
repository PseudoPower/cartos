idf_component_register(SRCS cart_esp32.c INCLUDE_DIRS . REQUIRES cartos PRIV_REQUIRES esp_timer vfs)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror -Wshadow -Wconversion)
