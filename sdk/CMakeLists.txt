# All an application may link. Guest calls stay unresolved here; the final host
# program supplies them through cartos_native_runtime.
add_library(cartos_app_sdk INTERFACE)
target_link_libraries(cartos_app_sdk INTERFACE cartos_abi)

function(cartos_add_app name)
    add_library(${name} STATIC ${ARGN})
    target_link_libraries(${name} PUBLIC cartos_app_sdk)
    cartos_apply_strict_warnings(${name})
endfunction()
