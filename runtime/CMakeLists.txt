add_library(cartos_native_runtime STATIC
    native/native_runner.c
    native/guest_native.c
    static_loader/cart_registry.c
    static_loader/static_loader.c
)
target_include_directories(cartos_native_runtime PUBLIC native static_loader)
target_link_libraries(cartos_native_runtime PUBLIC cartos_core)
cartos_apply_strict_warnings(cartos_native_runtime)
