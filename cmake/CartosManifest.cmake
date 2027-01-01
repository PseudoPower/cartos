# cartos_add_manifests(<target> <file.json>...)
# Manifests of native applications for the static registry.
# Host-side static library holding <stem>_manifest and <stem>_name per file.
# Python is a build tool of the headless and later trees, never of Core alone.
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(CARTOS_MANIFEST_GEN ${CMAKE_CURRENT_LIST_DIR}/../tools/cart_manifest_gen.py)

function(cartos_add_manifests target)
    set(out ${CMAKE_CURRENT_BINARY_DIR}/${target})
    set(sources "")
    foreach(json IN LISTS ARGN)
        get_filename_component(json ${json} ABSOLUTE)
        get_filename_component(stem ${json} NAME_WE)
        add_custom_command(
            OUTPUT ${out}/${stem}_manifest.c ${out}/${stem}_manifest.h
            COMMAND Python3::Interpreter ${CARTOS_MANIFEST_GEN} ${json} --arch native --symbol ${stem} --out-dir ${out}
            DEPENDS ${json} ${CARTOS_MANIFEST_GEN}
            VERBATIM
        )
        list(APPEND sources ${out}/${stem}_manifest.c)
    endforeach()
    add_library(${target} STATIC ${sources})
    target_include_directories(${target} PUBLIC ${out})
    target_link_libraries(${target} PUBLIC cartos_core)
    cartos_apply_strict_warnings(${target})
endfunction()
