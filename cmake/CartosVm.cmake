# cartvm, the RV32IM interpreter, pinned. Point CARTOS_CARTVM_DIR at a local tree
# to work offline or against a change of your own.
include(FetchContent)
set(CARTOS_CARTVM_DIR "" CACHE PATH "cartvm source tree, downloaded when empty")
if(CARTOS_CARTVM_DIR)
    add_subdirectory(${CARTOS_CARTVM_DIR} ${CMAKE_BINARY_DIR}/_deps/cartvm-build EXCLUDE_FROM_ALL)
else()
    FetchContent_Declare(cartos_cartvm
        GIT_REPOSITORY https://github.com/PseudoPower/cartvm.git
        GIT_TAG 216d203e46db54b4f1bc835e7f04c8516eaf38cd
    )
    FetchContent_MakeAvailable(cartos_cartvm)
endif()
target_compile_options(cartvm PRIVATE ${CARTOS_SAN_FLAGS})
