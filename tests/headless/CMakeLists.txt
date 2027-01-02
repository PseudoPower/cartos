function(cartos_headless_test name)
    add_executable(${name} ${name}.c)
    target_link_libraries(${name} PRIVATE ${ARGN})
    cartos_apply_test_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

# Applications also built as .cart run the same tests a second time in the VM,
# and both runs must exchange exactly the same data with the host.
set(HL_CARTS OFF)
if(CARTOS_WITH_VM AND CARTOS_RISCV_CC)
    set(HL_CARTS ON)
elseif(CARTOS_WITH_VM)
    message(STATUS "CARTOS_RISCV_CC is not set, skipping the tests that run compiled .cart files")
endif()
set(HL_CART_DIR ${CMAKE_CURRENT_BINARY_DIR}/carts)

# Libraries ending in _env or _stubs are swapped for their .cart variant.
function(cartos_headless_app_test name)
    cartos_headless_test(${name} ${ARGN})
    if(NOT HL_CARTS)
        return()
    endif()
    set(libs ${ARGN})
    list(TRANSFORM libs APPEND _cart REGEX "^cartos_headless_(env|stubs)$")
    add_executable(${name}_cart ${name}.c)
    target_link_libraries(${name}_cart PRIVATE ${libs})
    cartos_apply_test_warnings(${name}_cart)
    add_dependencies(${name}_cart headless_carts)
    add_test(NAME ${name}_cart COMMAND ${name}_cart)
    foreach(t ${name} ${name}_cart)
        set_tests_properties(${t} PROPERTIES FIXTURES_SETUP ${name}_traces
            ENVIRONMENT HL_TRACE=${CMAKE_CURRENT_BINARY_DIR}/${t}.trace)
    endforeach()
    add_test(NAME ${name}_same COMMAND ${CMAKE_COMMAND} -E compare_files
        ${name}.trace ${name}_cart.trace)
    set_tests_properties(${name}_same PROPERTIES FIXTURES_REQUIRED ${name}_traces
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endfunction()

cartos_headless_test(test_wire cartos_abi)

find_package(Threads REQUIRED)
add_library(cartos_headless_env STATIC hl_env.c)
target_include_directories(cartos_headless_env PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(cartos_headless_env PUBLIC cartos_native_runtime Threads::Threads)
cartos_apply_strict_warnings(cartos_headless_env)
if(HL_CARTS)
    add_library(cartos_headless_env_cart STATIC hl_env.c)
    target_include_directories(cartos_headless_env_cart PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(cartos_headless_env_cart PUBLIC HL_CART=1 HL_CART_DIR="${HL_CART_DIR}")
    target_link_libraries(cartos_headless_env_cart PUBLIC
        cartos_native_runtime cartos_rv32vm_runner Threads::Threads)
    cartos_apply_strict_warnings(cartos_headless_env_cart)
    add_subdirectory(carts)
endif()

cartos_add_app(app_script apps/app_script.c)
cartos_headless_app_test(test_native_runtime app_script cartos_headless_env)

cartos_add_manifests(headless_sample_manifests
    manifests/weread_sample.json manifests/bare_sample.json)
cartos_headless_test(test_manifest headless_sample_manifests)
add_test(NAME test_manifest_gen
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_manifest_gen.py)

cartos_add_manifests(headless_app_manifests
    manifests/launcher.json manifests/book.json manifests/plain.json manifests/reading.json)
cartos_add_app(app_launcher apps/app_launcher.c)
cartos_add_app(app_target apps/app_target.c)
cartos_headless_app_test(test_headless_catalog
    app_launcher app_target headless_app_manifests cartos_mod_catalog cartos_headless_env)

cartos_headless_app_test(test_headless_profile
    app_launcher app_target headless_app_manifests headless_sample_manifests
    cartos_mod_catalog cartos_profiles cartos_headless_env)

add_library(cartos_headless_golden STATIC golden.c)
target_include_directories(cartos_headless_golden PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
cartos_apply_strict_warnings(cartos_headless_golden)
cartos_headless_test(test_abi_ui cartos_abi cartos_headless_golden)
cartos_headless_test(test_abi_media cartos_abi cartos_headless_golden)

# Doubles for services that arrive in later milestones.
add_library(cartos_headless_stubs STATIC stub_ui.c stub_audio.c stub_reader.c)
target_link_libraries(cartos_headless_stubs PUBLIC cartos_ui_surface cartos_headless_env)
cartos_apply_strict_warnings(cartos_headless_stubs)
if(HL_CARTS)
    add_library(cartos_headless_stubs_cart STATIC stub_ui.c stub_audio.c stub_reader.c)
    target_link_libraries(cartos_headless_stubs_cart PUBLIC cartos_ui_surface cartos_headless_env_cart)
    cartos_apply_strict_warnings(cartos_headless_stubs_cart)
endif()
cartos_headless_app_test(test_headless_starsand
    app_starsand starsand_manifest cartos_mod_timer cartos_profiles cartos_headless_stubs)
cartos_headless_test(test_starsand_rules app_starsand)
target_include_directories(test_starsand_rules PRIVATE ${PROJECT_SOURCE_DIR}/apps/starsand)
cartos_headless_app_test(test_canvas app_script cartos_headless_stubs)
cartos_add_app(app_audio apps/app_audio.c)
cartos_headless_app_test(test_headless_audio app_audio cartos_headless_stubs)
cartos_add_app(app_reader apps/app_reader.c)
cartos_headless_app_test(test_headless_reader
    app_reader headless_app_manifests cartos_profiles cartos_headless_stubs)

cartos_add_app(app_math apps/app_math.c)
cartos_headless_app_test(test_headless_math app_math cartos_headless_env)
cartos_add_app(app_zero apps/app_zero.c)
cartos_headless_app_test(test_headless_zero app_zero cartos_headless_env)
if(HL_CARTS)
    cartos_headless_test(test_cart_mixed app_script cartos_headless_env_cart cartos_mod_catalog)
    add_dependencies(test_cart_mixed headless_carts)
endif()

cartos_headless_test(test_keys cartos_key_tables)
cartos_headless_test(test_keys_oracle cartos_mod_keys)
target_include_directories(test_keys_oracle PRIVATE ${PROJECT_SOURCE_DIR}/tests/vouch_gen)

# ---- .cart format, loaders and the VM runner ----
add_library(cartos_headless_cart_build STATIC cart_build.c)
target_include_directories(cartos_headless_cart_build PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(cartos_headless_cart_build PUBLIC cartos_cart_loader)
cartos_apply_strict_warnings(cartos_headless_cart_build)
cartos_headless_test(test_cart_image cartos_headless_cart_build)
if(CARTOS_WITH_VM)
    cartos_headless_test(test_rv32vm cartos_headless_cart_build cartos_rv32vm_runner)
    cartos_headless_test(fuzz_cart cartos_headless_cart_build cartos_rv32vm_runner)
endif()
add_test(NAME test_cart_pack
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_cart_pack.py)

# The guest's own memcpy and friends, renamed so that the host keeps its own.
add_library(cartos_headless_guest_libc STATIC ${PROJECT_SOURCE_DIR}/sdk/cart/libc.c)
target_link_libraries(cartos_headless_guest_libc PUBLIC cartos_abi)
target_compile_options(cartos_headless_guest_libc PRIVATE -fno-builtin)
target_include_directories(cartos_headless_guest_libc PRIVATE ${PROJECT_SOURCE_DIR}/sdk/cart/include)
foreach(f memcpy memmove memset memcmp memchr strlen strcmp strncmp)
    target_compile_definitions(cartos_headless_guest_libc PRIVATE ${f}=g_${f})
endforeach()
cartos_apply_strict_warnings(cartos_headless_guest_libc)
cartos_headless_test(test_guest_libc cartos_headless_guest_libc)
