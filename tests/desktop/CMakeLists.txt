function(cartos_desktop_test name)
    add_executable(${name} ${name}.c)
    target_link_libraries(${name} PRIVATE ${ARGN})
    target_compile_definitions(${name} PRIVATE _POSIX_C_SOURCE=200809L _DARWIN_C_SOURCE)
    cartos_apply_test_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
    set(timeout 120)
    if(CARTOS_SAN_FLAGS)
        set(timeout 300)
    endif()
    set_tests_properties(${name} PROPERTIES TIMEOUT ${timeout})
endfunction()

cartos_desktop_test(test_posix cartos_port_posix)

# The files of the ESP32 port, which need only a clock of ESP-IDF.
cartos_desktop_test(test_esp32_files cartos_module_api)
target_sources(test_esp32_files PRIVATE ${PROJECT_SOURCE_DIR}/ports/esp32/cart_esp32_files.c)
target_include_directories(test_esp32_files PRIVATE ${PROJECT_SOURCE_DIR}/ports/esp32 esp_stub)

# The port to electronic paper, against the public headers of eink_bsp.
set(CARTOS_EINK_BSP_DIR ${PROJECT_SOURCE_DIR}/../eink-firmware/components/eink_bsp CACHE PATH "The component eink_bsp")
if(EXISTS ${CARTOS_EINK_BSP_DIR}/include/bsp_display.h)
    cartos_desktop_test(test_eink cartos_core cartos_port_panel cartos_key_tables)
    target_sources(test_eink PRIVATE ${PROJECT_SOURCE_DIR}/ports/esp32_eink/cart_eink.c)
    target_include_directories(test_eink PRIVATE ${PROJECT_SOURCE_DIR}/ports/esp32 ${PROJECT_SOURCE_DIR}/ports/esp32_eink)
    target_include_directories(test_eink SYSTEM PRIVATE ${CARTOS_EINK_BSP_DIR}/include)
    cartos_desktop_test(test_speaker cartos_core cartos_module_api m)
    target_sources(test_speaker PRIVATE ${PROJECT_SOURCE_DIR}/ports/esp32_eink/cart_speaker.c)
    target_include_directories(test_speaker PRIVATE ${PROJECT_SOURCE_DIR}/ports/esp32 ${PROJECT_SOURCE_DIR}/ports/esp32_eink)
    target_include_directories(test_speaker SYSTEM PRIVATE ${CARTOS_EINK_BSP_DIR}/include)
else()
    message(STATUS "No eink_bsp at CARTOS_EINK_BSP_DIR: test_eink is left out")
endif()

cartos_add_app(app_echo apps/app_echo.c)
cartos_desktop_test(test_ui_lvgl
    app_echo cartos_ui_lvgl cartos_pixel_font cartos_port_panel cartos_profiles cartos_headless_stubs)
cartos_desktop_test(test_font cartos_mod_font cartos_port_posix)

add_library(cartos_test_driver STATIC driver.c)
target_include_directories(cartos_test_driver PUBLIC .)
target_link_libraries(cartos_test_driver PUBLIC cartos_headless_env cartos_app_sdk)
cartos_apply_test_warnings(cartos_test_driver)

# Books for the reader: one made here, one of ibreader's own, two that are none.
set(books ${CMAKE_CURRENT_BINARY_DIR}/books)
file(MAKE_DIRECTORY ${books})
file(WRITE ${books}/junk.ikb "This is not a book, but it is long enough to hold the header of one. Or nearly.............")
file(WRITE ${books}/short.ikb "x")
configure_file(${CARTOS_IBREADER_SRC}/tests/testdata/sample_book.ikb ${books}/sample.ikb COPYONLY)
add_custom_command(OUTPUT ${books}/book.ikb
    COMMAND ${CMAKE_COMMAND} -DOUT=${books}/book.txt -P ${CMAKE_CURRENT_SOURCE_DIR}/make_book.cmake
    COMMAND txt2ikb ${books}/book.txt -o ${books}/book.ikb --title 渡口 --lang zh-CN --timestamp 0
    DEPENDS make_book.cmake txt2ikb VERBATIM)
add_custom_target(cartos_books DEPENDS ${books}/book.ikb)

cartos_desktop_test(test_ibreader
    cartos_test_driver cartos_mod_ibreader ibreader::reader cartos_port_posix cartos_port_panel)
target_compile_definitions(test_ibreader PRIVATE BOOK_DIR="${books}" BOOK="book.ikb")
add_dependencies(test_ibreader cartos_books)
add_library(cartos_epub_gen STATIC epub_gen.c ${CARTOS_MINIZ_DIR}/miniz.c)
target_include_directories(cartos_epub_gen PUBLIC .)
target_include_directories(cartos_epub_gen SYSTEM PRIVATE ${CARTOS_MINIZ_DIR})
target_compile_options(cartos_epub_gen PRIVATE -w)
set_target_properties(cartos_epub_gen PROPERTIES C_EXTENSIONS ON) # ftello/fseeko in miniz.c on Linux
cartos_desktop_test(test_epub
    cartos_test_driver cartos_mod_ibreader ibreader::reader cartos_port_posix cartos_epub_gen)
target_compile_options(test_epub PRIVATE -Wno-frame-larger-than) # paths and pages on the stack of a desktop
cartos_desktop_test(test_marks
    cartos_test_driver cartos_mod_ibreader ibreader::reader cartos_port_posix cartos_epub_gen)
target_compile_options(test_marks PRIVATE -Wno-frame-larger-than)
cartos_desktop_test(test_words
    cartos_test_driver cartos_mod_ibreader ibreader::reader cartos_port_posix cartos_epub_gen)
target_compile_options(test_words PRIVATE -Wno-frame-larger-than)
cartos_desktop_test(test_remote
    cartos_test_driver cartos_mod_ibreader ibreader::reader cartos_port_posix cartos_epub_gen)
target_compile_options(test_remote PRIVATE -Wno-frame-larger-than)
target_compile_definitions(test_remote PRIVATE BOOK="${books}/book.ikb")
add_dependencies(test_remote cartos_books)
if(CARTOS_WITH_WEREAD)
    find_package(ZLIB REQUIRED)
    cartos_desktop_test(test_weread cartos_test_driver cartos_mod_weread cartos_port_posix)
    target_sources(test_weread PRIVATE ${PROJECT_SOURCE_DIR}/hosts/desktop/pretend_weread.c)
    target_include_directories(test_weread PRIVATE ${PROJECT_SOURCE_DIR}/hosts/desktop)
    target_link_libraries(test_weread PRIVATE ZLIB::ZLIB)
    target_compile_options(test_weread PRIVATE -Wno-frame-larger-than)
endif()
cartos_desktop_test(test_timer cartos_test_driver cartos_mod_timer)
cartos_desktop_test(test_settings cartos_test_driver cartos_mod_settings)
cartos_desktop_test(test_power cartos_test_driver cartos_mod_power)
cartos_desktop_test(test_files cartos_test_driver cartos_mod_files)
cartos_desktop_test(test_disk cartos_test_driver cartos_mod_disk)
cartos_desktop_test(test_wifi cartos_test_driver cartos_mod_wifi)
add_library(cartos_mp3_gen STATIC mp3_gen.c)
target_include_directories(cartos_mp3_gen PUBLIC .)
cartos_apply_test_warnings(cartos_mp3_gen)
cartos_desktop_test(test_audio cartos_test_driver cartos_mod_audio cartos_port_posix cartos_port_sim cartos_mp3_gen)
cartos_desktop_test(fuzz_music cartos_mod_audio cartos_mp3_gen)

# The host as a whole. The library of the tour has a book and 30 s of music.
cartos_add_app(app_bad apps/app_bad.c)
cartos_desktop_test(test_host app_bad app_launcher_ref cartos_ref_manifests cartos_desk)

if(CARTOS_WITH_VM)
    target_link_libraries(test_host PRIVATE cartos_headless_cart_build)
endif()

set(library ${CMAKE_CURRENT_BINARY_DIR}/library)
add_executable(make_wav make_wav.c)
cartos_apply_test_warnings(make_wav)
add_custom_command(OUTPUT ${library}/book.ikb ${library}/music.wav
    COMMAND ${CMAKE_COMMAND} -E make_directory ${library}
    COMMAND ${CMAKE_COMMAND} -E copy ${books}/book.ikb ${library}/book.ikb
    COMMAND make_wav ${library}/music.wav
    DEPENDS ${books}/book.ikb make_wav VERBATIM)
add_custom_target(cartos_library ALL DEPENDS ${library}/music.wav)
add_dependencies(cartos_library cartos_books)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/broken)
configure_file(${books}/junk.ikb ${CMAKE_CURRENT_BINARY_DIR}/broken/book.ikb COPYONLY)

function(cartos_replay name)
    add_test(NAME replay_${name} COMMAND cartos-host ${ARGN} --font none
        --headless-replay ${CMAKE_CURRENT_SOURCE_DIR}/replay/${name}.txt)
    set_tests_properties(replay_${name} PROPERTIES TIMEOUT 120)
endfunction()
if(CARTOS_WITH_VM AND CARTOS_RISCV_CC)
    set(carts "${CMAKE_BINARY_DIR}/carts")
    add_test(NAME inspect_file COMMAND cartos-host inspect "${carts}/music.cart")
    set_tests_properties(inspect_file PROPERTIES PASS_REGULAR_EXPRESSION "1, rv32im")
    add_test(NAME inspect_builtin COMMAND cartos-host inspect music --carts "${carts}")
    set_tests_properties(inspect_builtin PROPERTIES PASS_REGULAR_EXPRESSION "1, native")
    add_test(NAME check_file COMMAND cartos-host check music.cart)
    set_tests_properties(check_file PROPERTIES WORKING_DIRECTORY "${carts}")
    cartos_replay(music_cart --app "${carts}/music.cart" --library ${library})
    cartos_replay(starsand --launcher --carts "${carts}" --library ${library})
    add_test(NAME replay_starsand_font COMMAND cartos-host --launcher --carts "${carts}"
        --size 480x800 --format i1 --library ${library}
        --headless-replay ${CMAKE_CURRENT_SOURCE_DIR}/replay/starsand.txt)
    add_dependencies(test_host music_cart)
    cartos_replay(player_carts --player --carts "${carts}" --library ${library})
    target_compile_definitions(test_host PRIVATE MUSIC_CART="${carts}/music.cart")
endif()
cartos_replay(tour --launcher --library ${library})
# A pocket player with a collection of its own, by keys alone.
set(music ${CMAKE_CURRENT_BINARY_DIR}/music)
add_executable(make_music make_music.c)
target_link_libraries(make_music PRIVATE cartos_mp3_gen)
cartos_apply_test_warnings(make_music)
add_custom_command(OUTPUT ${music}/made
    COMMAND ${CMAKE_COMMAND} -E make_directory ${music}/夜曲
    COMMAND make_music ${music}
    COMMAND ${CMAKE_COMMAND} -E touch ${music}/made
    DEPENDS make_music VERBATIM)
add_custom_target(cartos_music ALL DEPENDS ${music}/made)
cartos_replay(player --player --library ${music})
cartos_replay(battery --player --battery 85 --library ${music})
cartos_replay(battery_large --launcher --battery "85 charging" --library ${library})
cartos_replay(status_bar --launcher --status-bar --battery 85 --library ${library})
cartos_replay(disk --player --disk --library ${music})
cartos_replay(wifi --launcher --wifi --status-bar --library ${library} --size 684x1216 --dpi 300 --format i1)
cartos_replay(broken_files --launcher --library ${CMAKE_CURRENT_BINARY_DIR}/broken)
cartos_replay(one_book --open ${library}/book.ikb --format i1)
# Writes beside the book, so it has one to itself, new every time.
set(marked ${CMAKE_CURRENT_BINARY_DIR}/marked)
add_test(NAME marks_none COMMAND ${CMAKE_COMMAND} -E rm -rf ${marked})
add_test(NAME marks_book COMMAND ${CMAKE_COMMAND} -E copy_directory ${library} ${marked})
set_tests_properties(marks_none PROPERTIES FIXTURES_SETUP marks_none)
set_tests_properties(marks_book PROPERTIES FIXTURES_REQUIRED marks_none FIXTURES_SETUP marks_book)
cartos_replay(marks --keep --open ${marked}/book.ikb --size 540x960 --dpi 234 --format i1)
set_tests_properties(replay_marks PROPERTIES FIXTURES_REQUIRED marks_book)
set(words ${CMAKE_CURRENT_BINARY_DIR}/words)
add_test(NAME words_card COMMAND test_words ${words})
set_tests_properties(words_card PROPERTIES FIXTURES_SETUP words_card)
cartos_replay(words --keep --open ${words}/words.epub --size 540x960 --dpi 234 --format i1)
set_tests_properties(replay_words PROPERTIES FIXTURES_REQUIRED words_card)
# What is changed in the first is still so in the second.
set(keys ${CMAKE_CURRENT_BINARY_DIR}/keys)
set(paper --status-bar --size 684x1216 --dpi 300 --format i1)
add_test(NAME keys_none COMMAND ${CMAKE_COMMAND} -E rm -rf ${keys})
add_test(NAME keys_book COMMAND ${CMAKE_COMMAND} -E copy_directory ${library} ${keys})
set_tests_properties(keys_none PROPERTIES FIXTURES_SETUP keys_none)
set_tests_properties(keys_book PROPERTIES FIXTURES_REQUIRED keys_none FIXTURES_SETUP keys_book)
foreach(name keys keys_restart)
    cartos_replay(${name} --launcher --library ${keys} --keys ${keys}/changed ${paper})
    set_tests_properties(replay_${name} PROPERTIES FIXTURES_REQUIRED keys_book)
endforeach()
cartos_replay(haptic --launcher --library ${keys} --keys ${keys}/haptic ${paper})
set_tests_properties(replay_haptic PROPERTIES FIXTURES_REQUIRED keys_book)
set_tests_properties(replay_keys PROPERTIES FIXTURES_SETUP keys_changed)
set_tests_properties(replay_keys_restart PROPERTIES FIXTURES_REQUIRED "keys_book;keys_changed")
if(CARTOS_WITH_WEREAD)
    set(weread ${CMAKE_CURRENT_BINARY_DIR}/weread)
    add_test(NAME weread_none COMMAND ${CMAKE_COMMAND} -E rm -rf ${weread})
    add_test(NAME weread_card COMMAND ${CMAKE_COMMAND} -E make_directory ${weread})
    set_tests_properties(weread_none PROPERTIES FIXTURES_SETUP weread_none)
    set_tests_properties(weread_card PROPERTIES FIXTURES_REQUIRED weread_none FIXTURES_SETUP weread_card)
    cartos_replay(weread --keep --app weread --weread pretend --library ${weread} --size 540x960 --dpi 234 --format i1)
    set_tests_properties(replay_weread PROPERTIES FIXTURES_REQUIRED weread_card)
    cartos_replay(shelf --keep --launcher --weread pretend --library ${weread} --status-bar --size 684x1216 --dpi 300 --format i1)
    set_tests_properties(replay_shelf PROPERTIES FIXTURES_REQUIRED weread_card DEPENDS replay_weread)
    cartos_replay(keys_weread --keep --launcher --weread pretend --library ${keys} --keys ${keys}/weread ${paper})
    set_tests_properties(replay_keys_weread PROPERTIES FIXTURES_REQUIRED keys_book)
endif()
if(CARTOS_WITH_SDL)
    cartos_desktop_test(test_window cartos_desk cartos_ref_apps)
    target_compile_definitions(test_window PRIVATE LIBRARY_DIR="${library}")
    add_dependencies(test_window cartos_library)
endif()

# T23 and the exit conditions of M3.
cartos_desktop_test(test_acceptance cartos_desk cartos_ref_apps cartos_epub_gen)
target_compile_definitions(test_acceptance PRIVATE LIBRARY_DIR="${library}")
add_dependencies(test_acceptance cartos_library)
if(CARTOS_WITH_VM AND CARTOS_RISCV_CC)
    # Keep test-only fault fixtures out of the distributable cartridges.
    set(mixed "${CMAKE_CURRENT_BINARY_DIR}/mixed")
    add_custom_target(mixed_carts
        COMMAND ${CMAKE_COMMAND} -E make_directory "${mixed}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_PROPERTY:rogue,CART_FILE>
            $<TARGET_PROPERTY:starsand_cart,CART_FILE> "${mixed}/"
        DEPENDS rogue starsand_cart VERBATIM)
    add_dependencies(test_acceptance mixed_carts)
    target_compile_definitions(test_acceptance PRIVATE MIXED_DIR="${mixed}")
    target_include_directories(test_acceptance PRIVATE ../headless/apps)
    if(CARTOS_WITH_SDL)
        target_compile_definitions(test_window PRIVATE CARTS_DIR="${carts}")
        add_dependencies(test_window starsand_cart)
    endif()
endif()
set(with_weread)
if(CARTOS_WITH_WEREAD)
    set(with_weread $<TARGET_FILE:cartos_mod_weread>)
endif()
add_test(NAME no_heap_of_their_own COMMAND ${CMAKE_COMMAND} -E env NM=${CMAKE_NM}
    ${PROJECT_SOURCE_DIR}/tools/check_heap.sh $<TARGET_FILE:lvgl> $<TARGET_FILE:reader> $<TARGET_FILE:ikb>
    $<TARGET_FILE:cartos_mod_ibreader> $<TARGET_FILE:cartos_ui_lvgl> $<TARGET_FILE:cartos_mod_font>
    $<TARGET_FILE:cartos_mod_timer> $<TARGET_FILE:cartos_mod_files> $<TARGET_FILE:cartos_mod_settings> $<TARGET_FILE:cartos_ui_surface> $<TARGET_FILE:cartos_mod_audio> $<TARGET_FILE:cartos_mod_disk> $<TARGET_FILE:cartos_mod_wifi>
    $<TARGET_FILE:cartos_mod_power> $<TARGET_FILE:cartos_mod_keys> ${with_weread})
