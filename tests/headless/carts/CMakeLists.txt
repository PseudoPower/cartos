# One file per application ID, as a product would have them.
add_custom_target(headless_carts)
add_custom_target(headless_starsand
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_PROPERTY:starsand_cart,CART_FILE>
        ${CMAKE_CURRENT_BINARY_DIR}/starsand.cart
    DEPENDS starsand_cart VERBATIM)
add_dependencies(headless_carts headless_starsand)
function(headless_cart id app)
    cartos_add_cart(${id} ENTRY ${app} MANIFEST ../manifests/${id}.json SOURCES ../apps/${app}.c ${ARGN})
    add_dependencies(headless_carts ${id})
endfunction()
headless_cart(home app_script)
headless_cart(b app_script)
headless_cart(fallback app_script)
headless_cart(launcher app_launcher)
headless_cart(book app_target)
headless_cart(plain app_target)
headless_cart(music app_audio)
headless_cart(reading app_reader)
cartos_add_cart(weread_sample OUTPUT_NAME weread ENTRY app_target MANIFEST ../manifests/weread_sample.json SOURCES ../apps/app_target.c)
add_dependencies(headless_carts weread_sample)
headless_cart(math app_math)
headless_cart(zero app_zero)
headless_cart(rogue app_rogue)
cartos_add_cart(data ENTRY app_data MANIFEST ../manifests/data.json SOURCES app_data.c
    STACK_BYTES 1040 ALLOW_DATA)
add_dependencies(headless_carts data)
