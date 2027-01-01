# The parts of CartOS a player needs, as one component. No books and no outline
# fonts; font_none.c stands in for the latter.
get_filename_component(root ${CMAKE_CURRENT_LIST_DIR}/../../../.. ABSOLUTE)
set(dirs core/src runtime/native runtime/static_loader runtime/cart_loader runtime/runners/rv32vm
    profiles modules/mod_audio modules/mod_catalog modules/mod_disk modules/mod_library modules/mod_power modules/mod_settings modules/mod_timer
    modules/ui_surface modules/ui_lvgl modules/ui_lvgl/font sdk/catalog sdk/ui_builder sdk/reader_ui
    apps/launcher apps/music apps/settings apps/disk apps/inkbook_reader)
set(srcs "")
foreach(d IN LISTS dirs)
    file(GLOB found ${root}/${d}/*.c)
    list(APPEND srcs ${found})
endforeach()
idf_component_register(SRCS ${srcs} ${root}/hosts/common/ref_apps.c font_none.c
    INCLUDE_DIRS ${root}/abi/include ${root}/core/include ${root}/modules/include ${root}/modules/mod_font
        ${root}/runtime/native ${root}/runtime/static_loader ${root}/runtime/cart_loader ${root}/runtime/runners/rv32vm
        ${root}/profiles
        ${root}/modules/mod_audio ${root}/modules/mod_catalog ${root}/modules/mod_disk ${root}/modules/mod_library ${root}/modules/mod_power
        ${root}/modules/mod_settings
        ${root}/modules/mod_timer ${root}/modules/ui_surface ${root}/modules/ui_lvgl
        ${root}/modules/ui_lvgl/conf ${root}/modules/ui_lvgl/font ${root}/hosts/common
    PRIV_INCLUDE_DIRS ${root}/core/src ${root}/sdk/catalog/include ${root}/sdk/ui_builder/include
        ${root}/sdk/reader_ui/include)

include(${root}/cmake/CartosFetch.cmake)
file(GLOB_RECURSE lvgl_sources ${lvgl_src}/src/*.c)
add_library(lvgl STATIC ${lvgl_sources})
target_include_directories(lvgl SYSTEM PUBLIC ${lvgl_src} ${root}/modules/ui_lvgl/conf)
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE LV_KCONFIG_IGNORE)
target_compile_options(lvgl PRIVATE -w)
target_include_directories(${COMPONENT_LIB} SYSTEM PRIVATE ${CARTOS_MINIMP3_SRC})
# They call each other: LVGL takes its heap from ui_lvgl.
target_link_libraries(${COMPONENT_LIB} PUBLIC lvgl)
target_link_libraries(lvgl PRIVATE ${COMPONENT_LIB})

# For applications from the card.
include(${root}/cmake/CartosVm.cmake)
target_link_libraries(${COMPONENT_LIB} PUBLIC cartvm)

set(out ${CMAKE_CURRENT_BINARY_DIR}/manifests)
idf_build_get_property(python PYTHON)
foreach(app launcher music settings disk inkbook_reader)
    file(GLOB icons ${root}/apps/${app}/*.png)
    add_custom_command(OUTPUT ${out}/${app}_manifest.c ${out}/${app}_manifest.h
        COMMAND ${python} ${root}/tools/cart_manifest_gen.py ${root}/apps/${app}/${app}.json
            --arch native --symbol ${app} --out-dir ${out}
        DEPENDS ${root}/apps/${app}/${app}.json ${icons} ${root}/tools/cart_manifest_gen.py VERBATIM)
    target_sources(${COMPONENT_LIB} PRIVATE ${out}/${app}_manifest.c ${out}/${app}_manifest.h)
endforeach()
target_include_directories(${COMPONENT_LIB} PRIVATE ${out})
