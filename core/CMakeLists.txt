add_library(cartos_core STATIC
    src/cart_mem.c
    src/cart_handle.c
    src/cart_event.c
    src/cart_async.c
    src/cart_preflight.c
    src/cart_host.c
)

set_target_properties(cartos_core PROPERTIES
    OUTPUT_NAME cartos
)

target_include_directories(cartos_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# Header-only, types shared with Guest code. Core needs nothing else.
target_link_libraries(cartos_core PUBLIC cartos_abi)

cartos_apply_strict_warnings(cartos_core)
