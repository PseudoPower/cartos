find_package(Threads REQUIRED)

add_library(cartos_port_posix STATIC posix/cart_posix.c)
target_include_directories(cartos_port_posix PUBLIC posix)
target_link_libraries(cartos_port_posix PUBLIC cartos_core cartos_module_api Threads::Threads)
target_compile_definitions(cartos_port_posix PRIVATE _POSIX_C_SOURCE=200809L _DARWIN_C_SOURCE)
cartos_apply_strict_warnings(cartos_port_posix)

add_library(cartos_port_sim STATIC sim/cart_sim_pcm.c)
target_include_directories(cartos_port_sim PUBLIC sim)
target_link_libraries(cartos_port_sim PUBLIC cartos_module_api)
cartos_apply_strict_warnings(cartos_port_sim)

add_library(cartos_port_panel STATIC panel/cart_soft_panel.c)
target_include_directories(cartos_port_panel PUBLIC panel)
target_link_libraries(cartos_port_panel PUBLIC cartos_module_api)
cartos_apply_strict_warnings(cartos_port_panel)

if(CARTOS_WITH_SDL)
    find_package(SDL2 QUIET CONFIG)
    if(NOT SDL2_FOUND)
        message(FATAL_ERROR "SDL2 not found. Install it (brew install sdl2, apt install libsdl2-dev) "
            "or configure with -DCARTOS_WITH_SDL=OFF to do without a window.")
    endif()
    add_library(cartos_port_sdl STATIC posix_sdl/cart_sdl.c)
    target_include_directories(cartos_port_sdl PUBLIC posix_sdl)
    # SDL2main would rename main(), which nobody here needs.
    target_link_libraries(cartos_port_sdl PUBLIC cartos_module_api cartos_port_panel SDL2::SDL2)
    target_compile_definitions(cartos_port_sdl PUBLIC SDL_MAIN_HANDLED=1)
    get_target_property(inc SDL2::SDL2 INTERFACE_INCLUDE_DIRECTORIES)
    target_include_directories(cartos_port_sdl SYSTEM PUBLIC ${inc})
    cartos_apply_strict_warnings(cartos_port_sdl)
endif()
