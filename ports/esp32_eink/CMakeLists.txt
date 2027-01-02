# Needs the components cartos and eink_bsp of the project.
idf_component_register(SRCS cart_eink.c cart_speaker.c ../panel/cart_soft_panel.c INCLUDE_DIRS . ../panel REQUIRES cartos esp32 eink_bsp)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror -Wshadow -Wconversion)
