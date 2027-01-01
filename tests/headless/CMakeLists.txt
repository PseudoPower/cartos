function(cartos_headless_test name)
    add_executable(${name} ${name}.c)
    target_link_libraries(${name} PRIVATE ${ARGN})
    cartos_apply_strict_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

cartos_headless_test(test_wire cartos_abi)
