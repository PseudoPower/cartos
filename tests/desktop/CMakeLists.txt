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
