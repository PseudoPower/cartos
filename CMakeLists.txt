cmake_minimum_required(VERSION 3.16)
project(cartos C)

include(CTest)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(CARTOS_BUILD_CORE_ONLY "Build only zero-dependency CartOS Core; M1 tests follow BUILD_TESTING" OFF)
option(CARTOS_BUILD_HEADLESS "Stop at the M2 tree: ABI, native runtime, catalog, profiles, SDK and headless tests, no external sources" OFF)
# The VM is one more source to fetch, so the headless build has to ask for it.
set(vm_default ON)
if(CARTOS_BUILD_HEADLESS)
    set(vm_default OFF)
endif()
option(CARTOS_WITH_VM "Run .cart applications in the cartvm interpreter" ${vm_default})
option(CARTOS_CHECK_FRAMES "Enable -Wframe-larger-than=512 on Core and tests" OFF)
option(CARTOS_WITH_SDL "Give the desktop host a window and sound through SDL2" ON)
set(CARTOS_SANITIZER "" CACHE STRING "Sanitizer preset: empty/none, address-undefined, thread")

if(CARTOS_BUILD_CORE_ONLY AND CARTOS_BUILD_HEADLESS)
    message(FATAL_ERROR "CARTOS_BUILD_CORE_ONLY and CARTOS_BUILD_HEADLESS cannot both be ON.")
endif()

set(CARTOS_SAN_FLAGS "")
if(CARTOS_SANITIZER STREQUAL "address-undefined")
    set(CARTOS_SAN_FLAGS -fsanitize=address,undefined -fno-omit-frame-pointer)
elseif(CARTOS_SANITIZER STREQUAL "thread")
    set(CARTOS_SAN_FLAGS -fsanitize=thread -fno-omit-frame-pointer)
elseif(NOT CARTOS_SANITIZER STREQUAL "" AND NOT CARTOS_SANITIZER STREQUAL "none")
    message(FATAL_ERROR "Unsupported CARTOS_SANITIZER='${CARTOS_SANITIZER}'. Use '', 'none', 'address-undefined', or 'thread'.")
endif()

function(cartos_apply_strict_warnings target_name)
    target_compile_options(${target_name} PRIVATE
        -Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion
    )
    if(CARTOS_CHECK_FRAMES)
        target_compile_options(${target_name} PRIVATE -Wframe-larger-than=512)
    endif()
    if(CARTOS_SAN_FLAGS)
        target_compile_options(${target_name} PRIVATE ${CARTOS_SAN_FLAGS})
        target_link_options(${target_name} PRIVATE ${CARTOS_SAN_FLAGS})
    endif()
endfunction()

# Tests keep the Clang frame limit. GCC gives every assert expression its own
# temporaries, so its figure for a long test body says nothing about the product.
function(cartos_apply_test_warnings target_name)
    cartos_apply_strict_warnings(${target_name})
    if(CARTOS_CHECK_FRAMES AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
        target_compile_options(${target_name} PRIVATE -Wno-frame-larger-than)
    elseif(CARTOS_CHECK_FRAMES)
        # Otherwise main() absorbs every test and is measured as one frame.
        target_compile_options(${target_name} PRIVATE -fno-inline)
    endif()
endfunction()

add_subdirectory(abi)
add_subdirectory(core)

# CARTOS_BUILD_CORE_ONLY ends here, CARTOS_BUILD_HEADLESS after the M2 layers.
# The default goes on to the desktop host and fetches what CartosDeps lists.

if(BUILD_TESTING)
    find_package(Threads REQUIRED)

    add_library(cartos_mock_runtime STATIC
        runtime/mock/mock_runner.c
        runtime/mock/mock_loader.c
    )
    target_include_directories(cartos_mock_runtime PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/runtime/mock
    )
    target_link_libraries(cartos_mock_runtime PUBLIC cartos_core)
    cartos_apply_strict_warnings(cartos_mock_runtime)

    add_executable(test_contracts tests/test_contracts.c)
    target_include_directories(test_contracts PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/core/src)
    target_link_libraries(test_contracts PRIVATE cartos_core)
    cartos_apply_test_warnings(test_contracts)
    add_test(NAME test_contracts COMMAND test_contracts)

    add_executable(test_rules tests/test_rules.c)
    target_include_directories(test_rules PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/core/src)
    target_link_libraries(test_rules PRIVATE cartos_core)
    cartos_apply_test_warnings(test_rules)
    add_test(NAME test_rules COMMAND test_rules)

    add_executable(test_memory tests/test_memory.c)
    target_include_directories(test_memory PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/core/src)
    target_link_libraries(test_memory PRIVATE cartos_core Threads::Threads)
    cartos_apply_test_warnings(test_memory)
    add_test(NAME test_memory COMMAND test_memory)

    add_executable(test_core tests/test_core.c)
    target_include_directories(test_core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/core/src)
    target_link_libraries(test_core PRIVATE cartos_mock_runtime Threads::Threads)
    cartos_apply_test_warnings(test_core)
    add_test(NAME test_core COMMAND test_core)
endif()

if(NOT CARTOS_BUILD_CORE_ONLY)
    include(cmake/CartosManifest.cmake)
    include(cmake/CartosCart.cmake)
    if(CARTOS_WITH_VM)
        include(cmake/CartosVm.cmake)
    endif()
    add_subdirectory(sdk)
    add_subdirectory(runtime)
    if(NOT CARTOS_BUILD_HEADLESS)
        include(cmake/CartosDeps.cmake)
    endif()
    add_subdirectory(modules)
    add_subdirectory(profiles)
    if(BUILD_TESTING)
        add_subdirectory(tests/headless)
    endif()
    if(NOT CARTOS_BUILD_HEADLESS)
        add_subdirectory(ports)
        add_subdirectory(apps)
        add_subdirectory(hosts/desktop)
        if(BUILD_TESTING)
            add_subdirectory(tests/desktop)
        endif()
    endif()
endif()
