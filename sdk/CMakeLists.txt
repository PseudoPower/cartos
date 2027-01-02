# All an application may link. Guest calls stay unresolved here; the final host
# program supplies them through cartos_native_runtime.
add_library(cartos_app_sdk STATIC
    catalog/cart_catalog.c
    file_picker/cart_file_picker.c
    ui_builder/cart_ui.c
    reader_ui/cart_reader_ui.c
    reader_ui/cart_reader_menu.c
    reader_ui/cart_reader_marks.c
)
target_include_directories(cartos_app_sdk PUBLIC
    catalog/include file_picker/include ui_builder/include reader_ui/include)
target_link_libraries(cartos_app_sdk PUBLIC cartos_abi)
cartos_apply_strict_warnings(cartos_app_sdk)

function(cartos_add_app name)
    add_library(${name} STATIC ${ARGN})
    target_link_libraries(${name} PUBLIC cartos_app_sdk)
    cartos_apply_strict_warnings(${name})
endfunction()
