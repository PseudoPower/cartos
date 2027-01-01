function(cartos_desktop_test name)
    add_executable(${name} ${name}.c)
    target_link_libraries(${name} PRIVATE ${ARGN})
    target_compile_definitions(${name} PRIVATE _POSIX_C_SOURCE=200809L _DARWIN_C_SOURCE)
    cartos_apply_test_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 120)
endfunction()

cartos_desktop_test(test_posix cartos_port_posix)

cartos_add_app(app_echo apps/app_echo.c)
cartos_desktop_test(test_ui_lvgl
    app_echo cartos_ui_lvgl cartos_port_panel cartos_profiles cartos_headless_stubs)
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
    cartos_test_driver cartos_mod_ibreader cartos_ibreader_builtin cartos_port_posix cartos_port_panel)
target_compile_definitions(test_ibreader PRIVATE BOOK_DIR="${books}" BOOK="book.ikb")
add_dependencies(test_ibreader cartos_books)
cartos_desktop_test(test_audio cartos_test_driver cartos_mod_audio cartos_port_posix)
