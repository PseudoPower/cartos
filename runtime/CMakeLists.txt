add_library(cartos_native_runtime STATIC
    native/native_runner.c
    native/guest_native.c
    static_loader/cart_registry.c
    static_loader/static_loader.c
)
target_include_directories(cartos_native_runtime PUBLIC native static_loader)
target_link_libraries(cartos_native_runtime PUBLIC cartos_core)
cartos_apply_strict_warnings(cartos_native_runtime)

# .cart files: format and loaders. Knows nothing about the interpreter.
add_library(cartos_cart_loader STATIC
    cart_loader/cart_image.c
    cart_loader/cart_loader.c
    cart_loader/cart_loader_pair.c
    cart_loader/cart_source.c
)
target_include_directories(cartos_cart_loader PUBLIC cart_loader ../modules/include)
target_link_libraries(cartos_cart_loader PUBLIC cartos_native_runtime cartos_module_api)
cartos_apply_strict_warnings(cartos_cart_loader)

if(CARTOS_WITH_VM)
    add_library(cartos_rv32vm_runner STATIC runners/rv32vm/rv32vm_runner.c)
    target_include_directories(cartos_rv32vm_runner PUBLIC runners/rv32vm)
    target_link_libraries(cartos_rv32vm_runner PUBLIC cartos_cart_loader cartvm)
    cartos_apply_strict_warnings(cartos_rv32vm_runner)
endif()
