function(cartos_headless_test name)
    add_executable(${name} ${name}.c)
    target_link_libraries(${name} PRIVATE ${ARGN})
    cartos_apply_test_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

cartos_headless_test(test_wire cartos_abi)

find_package(Threads REQUIRED)
add_library(cartos_headless_env STATIC hl_env.c)
target_include_directories(cartos_headless_env PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(cartos_headless_env PUBLIC cartos_native_runtime Threads::Threads)
cartos_apply_strict_warnings(cartos_headless_env)

cartos_add_app(app_script apps/app_script.c)
cartos_headless_test(test_native_runtime app_script cartos_headless_env)

cartos_add_manifests(headless_sample_manifests
    manifests/weread_sample.json manifests/bare_sample.json)
cartos_headless_test(test_manifest headless_sample_manifests)
add_test(NAME test_manifest_gen
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_manifest_gen.py)

cartos_add_manifests(headless_app_manifests
    manifests/launcher.json manifests/book.json manifests/plain.json manifests/reading.json)
cartos_add_app(app_launcher apps/app_launcher.c)
cartos_add_app(app_target apps/app_target.c)
cartos_headless_test(test_headless_catalog
    app_launcher app_target headless_app_manifests cartos_mod_catalog cartos_headless_env)

cartos_headless_test(test_headless_profile
    app_launcher app_target headless_app_manifests headless_sample_manifests
    cartos_mod_catalog cartos_profiles cartos_headless_env)

add_library(cartos_headless_golden STATIC golden.c)
target_include_directories(cartos_headless_golden PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
cartos_apply_strict_warnings(cartos_headless_golden)
cartos_headless_test(test_abi_ui cartos_abi cartos_headless_golden)
cartos_headless_test(test_abi_media cartos_abi cartos_headless_golden)

# Doubles for services that arrive in later milestones.
add_library(cartos_headless_stubs STATIC stub_ui.c stub_audio.c stub_reader.c)
target_link_libraries(cartos_headless_stubs PUBLIC cartos_headless_env)
cartos_apply_strict_warnings(cartos_headless_stubs)
cartos_headless_test(test_canvas app_script cartos_headless_stubs)
cartos_add_app(app_audio apps/app_audio.c)
cartos_headless_test(test_headless_audio app_audio cartos_headless_stubs)
cartos_add_app(app_reader apps/app_reader.c)
cartos_headless_test(test_headless_reader
    app_reader headless_app_manifests cartos_profiles cartos_headless_stubs)
