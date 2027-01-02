# cartos_add_cart(<name> ENTRY <symbol> MANIFEST <file.json> SOURCES <file>...
#                 [STACK_BYTES <n>] [ALLOW_DATA] [OUTPUT_DIR <dir>] [OUTPUT_NAME <stem>])
# Builds <name>.cart from the sources cartos_add_app takes, with the RV32
# compiler in CARTOS_RISCV_CC. ENTRY names the application's cart_app_entry_t.
# The target <name> has the property CART_FILE. ALLOW_DATA accepts writable
# globals, which native builds of the same application would not reset.
set(CARTOS_RISCV_CC "" CACHE STRING "RV32 bare-metal GCC such as riscv32-esp-elf-gcc; enables .cart builds")
if(CARTOS_RISCV_CC STREQUAL "")
    file(GLOB tool_dirs LIST_DIRECTORIES true
        "$ENV{HOME}/.espressif/tools/riscv32-esp-elf/*/*/bin"
        "$ENV{HOME}/esp/*/tools/riscv32-esp-elf/*/*/bin")
    find_program(CARTOS_AUTO_RISCV_CC NAMES riscv32-esp-elf-gcc riscv64-unknown-elf-gcc
        PATHS ${tool_dirs})
    set(CARTOS_RISCV_CC "${CARTOS_AUTO_RISCV_CC}")
endif()
if(NOT CARTOS_RISCV_CC)
    return()
endif()

set(CARTOS_CART_SDK ${CMAKE_CURRENT_LIST_DIR}/../sdk)
set(CARTOS_CART_ABI ${CMAKE_CURRENT_LIST_DIR}/../abi/include)
set(CARTOS_CART_PACK ${CMAKE_CURRENT_LIST_DIR}/../tools/cart_pack.py)

# The extensions are spelled out because ESP GCC otherwise picks a libgcc with
# hardware floating point. Unaligned words need both -mno-strict-align and -mtune.
set(CARTOS_CART_FLAGS
    -march=rv32imc_zicsr_zifencei -mabi=ilp32 -mno-strict-align -mtune=size
    -std=c11 -Os -g -ffreestanding -ffunction-sections -fdata-sections -fno-common
    -fno-asynchronous-unwind-tables -fno-stack-protector
    -Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion
    -I${CARTOS_CART_ABI} -I${CARTOS_CART_SDK}/cart/include
    -I${CARTOS_CART_SDK}/catalog/include -I${CARTOS_CART_SDK}/ui_builder/include -I${CARTOS_CART_SDK}/file_picker/include
    -I${CARTOS_CART_SDK}/reader_ui/include)
file(GLOB CARTOS_CART_HEADERS CONFIGURE_DEPENDS
    ${CARTOS_CART_ABI}/*.h ${CARTOS_CART_SDK}/*/include/*.h)

# Ask for libgcc by path: without one for -march, GCC silently offers another,
# and that may use instructions the VM does not have.
set(CARTOS_CART_LIBGCC "")
foreach(march rv32imc_zicsr_zifencei rv32im_zicsr_zifencei rv32im)
    execute_process(
        COMMAND ${CARTOS_RISCV_CC} -march=${march} -mabi=ilp32 -print-libgcc-file-name
        OUTPUT_VARIABLE path OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(path MATCHES "/rv32imc?(_zicsr_zifencei)?/ilp32/libgcc\\.a$" AND EXISTS "${path}")
        set(CARTOS_CART_LIBGCC "${path}")
        break()
    endif()
endforeach()
if(NOT CARTOS_CART_LIBGCC)
    message(FATAL_ERROR "'${CARTOS_RISCV_CC}' does not work or has no libgcc for rv32im, ilp32")
endif()

# _cartos_cart_object(<out-var> <source> <object> [flag...])
function(_cartos_cart_object out source object)
    get_filename_component(source ${source} ABSOLUTE)
    get_filename_component(dir ${source} DIRECTORY)
    file(GLOB near CONFIGURE_DEPENDS ${dir}/*.h)
    add_custom_command(
        OUTPUT ${object}
        COMMAND ${CARTOS_RISCV_CC} ${CARTOS_CART_FLAGS} ${ARGN} -c ${source} -o ${object}
        DEPENDS ${source} ${near} ${CARTOS_CART_HEADERS}
        VERBATIM)
    set(${out} ${${out}} ${object} PARENT_SCOPE)
endfunction()

# The SDK, compiled once. The linker drops what an application does not use.
set(CARTOS_CART_SDK_OBJECTS "")
set(out ${CMAKE_BINARY_DIR}/cart_sdk)
file(MAKE_DIRECTORY ${out})
foreach(source cart/calls.S catalog/cart_catalog.c ui_builder/cart_ui.c file_picker/cart_file_picker.c reader_ui/cart_reader_ui.c
        reader_ui/cart_reader_menu.c reader_ui/cart_reader_marks.c)
    get_filename_component(stem ${source} NAME)
    _cartos_cart_object(CARTOS_CART_SDK_OBJECTS ${CARTOS_CART_SDK}/${source} ${out}/${stem}.o)
endforeach()
# Or GCC turns the loop in memcpy into a call to memcpy.
_cartos_cart_object(CARTOS_CART_SDK_OBJECTS ${CARTOS_CART_SDK}/cart/libc.c ${out}/libc.c.o
    -fno-builtin -fno-tree-loop-distribute-patterns)
add_custom_target(cartos_cart_sdk DEPENDS ${CARTOS_CART_SDK_OBJECTS})

function(cartos_add_cart name)
    cmake_parse_arguments(CART "ALLOW_DATA" "ENTRY;MANIFEST;STACK_BYTES;OUTPUT_DIR;OUTPUT_NAME" "SOURCES" ${ARGN})
    if(NOT CART_ENTRY OR NOT CART_MANIFEST OR NOT CART_SOURCES OR CART_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "cartos_add_cart(${name}): ENTRY, MANIFEST and SOURCES are required")
    endif()
    if(NOT CART_STACK_BYTES)
        set(CART_STACK_BYTES 8192)
    endif()
    set(allow "")
    if(CART_ALLOW_DATA)
        set(allow --allow-data)
    endif()
    set(out ${CMAKE_CURRENT_BINARY_DIR}/${name}.dir)
    file(MAKE_DIRECTORY ${out})
    get_filename_component(manifest ${CART_MANIFEST} ABSOLUTE)

    set(objects "")
    _cartos_cart_object(objects ${CARTOS_CART_SDK}/cart/start.S ${out}/start.S.o
        -DCART_APP_ENTRY=${CART_ENTRY})
    foreach(source IN LISTS CART_SOURCES)
        string(REGEX REPLACE "[^A-Za-z0-9_.]" "_" stem "${source}")
        _cartos_cart_object(objects ${source} ${out}/${stem}.o)
    endforeach()

    get_filename_component(dir ${manifest} DIRECTORY)
    file(GLOB icons CONFIGURE_DEPENDS ${dir}/*.png)
    set(elf ${out}/${name}.elf)
    if(NOT CART_OUTPUT_DIR)
        set(CART_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
    if(NOT CART_OUTPUT_NAME)
        set(CART_OUTPUT_NAME "${name}")
    endif()
    get_filename_component(dest "${CART_OUTPUT_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    file(MAKE_DIRECTORY "${dest}")
    set(cart "${dest}/${CART_OUTPUT_NAME}.cart")
    add_custom_command(
        OUTPUT ${elf}
        COMMAND ${CARTOS_RISCV_CC} ${CARTOS_CART_FLAGS} -nostdlib -static -Wl,--gc-sections
                -Wl,--fatal-warnings -Wl,-T,${CARTOS_CART_SDK}/cart/cart.ld
                -Wl,--defsym=__cart_stack_bytes=${CART_STACK_BYTES}
                ${objects} ${CARTOS_CART_SDK_OBJECTS} ${CARTOS_CART_LIBGCC} -o ${elf}
        DEPENDS ${objects} ${CARTOS_CART_SDK_OBJECTS} ${CARTOS_CART_SDK}/cart/cart.ld
        VERBATIM)
    add_custom_command(
        OUTPUT ${cart}
        COMMAND Python3::Interpreter ${CARTOS_CART_PACK} ${elf} --manifest ${manifest}
                --entry ${CART_ENTRY} ${allow} -o ${cart}
        DEPENDS ${elf} ${manifest} ${icons} ${CARTOS_CART_PACK} ${CARTOS_MANIFEST_GEN}
        VERBATIM)
    add_custom_target(${name} ALL DEPENDS ${cart})
    add_dependencies(${name} cartos_cart_sdk)
    set_target_properties(${name} PROPERTIES CART_FILE ${cart})
endfunction()
