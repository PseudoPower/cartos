# All an application may link. Guest calls stay unresolved here; the final host
# program supplies them through cartos_native_runtime.
add_library(cartos_app_sdk STATIC catalog/cart_catalog.c)
target_include_directories(cartos_app_sdk PUBLIC catalog/include)
target_link_libraries(cartos_app_sdk PUBLIC cartos_abi)
cartos_apply_strict_warnings(cartos_app_sdk)

function(cartos_add_app name)
    add_library(${name} STATIC ${ARGN})
    target_link_libraries(${name} PUBLIC cartos_app_sdk)
    cartos_apply_strict_warnings(${name})
endfunction()
