cmake_minimum_required(VERSION 3.24)
project(nrgltf VERSION 0.1.0 LANGUAGES CXX C)

option(NRGLTF_BUILD_TESTS "Build the nrglTF tests" ${PROJECT_IS_TOP_LEVEL})
set(NRGLTF_CONFORMANCE_ASSETS_DIR "" CACHE PATH
    "A checkout of KhronosGroup/glTF-Test-Assets-Interactivity; adds the conformance test when set")

if(EMSCRIPTEN)
    # the library reports invalid files with C++ exceptions, which Emscripten leaves out unless asked
    add_compile_options(-fwasm-exceptions)
    # Emscripten's default stack of 64 KB is too little for graphs with long chains of flows
    add_link_options(-fwasm-exceptions -sSTACK_SIZE=1MB)
endif()

include(FetchContent)
# simdjson is the JSON parser of fastgltf too, so the package carries a single one
FetchContent_Declare(simdjson
    GIT_REPOSITORY https://github.com/simdjson/simdjson.git
    GIT_TAG v3.13.0
    GIT_SHALLOW TRUE
    FIND_PACKAGE_ARGS 3)
set(SIMDJSON_DEVELOPER_MODE OFF CACHE BOOL "" FORCE)
# always linked in statically, so that a shared nrglTF is a single file
set(nrgltf_build_shared_libs ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
FetchContent_MakeAvailable(simdjson)
set(BUILD_SHARED_LIBS ${nrgltf_build_shared_libs})

add_library(nrgltf
    src/animation.cpp
    src/c_api.cpp
    src/container.cpp
    src/extensions.cpp
    src/graph.cpp
    src/math_ops.cpp
    src/operations.cpp
    src/runtime.cpp
    src/scene.cpp
    src/templates.cpp)
add_library(nrgltf::nrgltf ALIAS nrgltf)
target_compile_features(nrgltf PRIVATE cxx_std_23)
set_target_properties(nrgltf PROPERTIES
    CXX_EXTENSIONS OFF
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    POSITION_INDEPENDENT_CODE ON)
target_include_directories(nrgltf
    PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>
    PRIVATE src)
target_link_libraries(nrgltf PRIVATE simdjson::simdjson)
if(BUILD_SHARED_LIBS)
    target_compile_definitions(nrgltf PUBLIC NRGLTF_SHARED PRIVATE NRGLTF_BUILDING)
endif()
if(MSVC)
    target_compile_options(nrgltf PRIVATE /W4)
else()
    target_compile_options(nrgltf PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(EMSCRIPTEN)
    # nrgltf.mjs + nrgltf.wasm: the whole C interface as an ES module for browsers and Node
    file(STRINGS include/nrgltf/nrgltf.h nrgltf_api_lines REGEX "^NRGLTF_API ")
    set(nrgltf_exports "_malloc,_free")
    foreach(line IN LISTS nrgltf_api_lines)
        string(REGEX MATCH "nrgltf_[a-z0-9_]+\\(" name "${line}")
        string(REPLACE "(" "" name "${name}")
        string(APPEND nrgltf_exports ",_${name}")
    endforeach()
    add_executable(nrgltf_wasm wasm/empty.c)
    set_target_properties(nrgltf_wasm PROPERTIES OUTPUT_NAME nrgltf SUFFIX .mjs)
    target_link_libraries(nrgltf_wasm PRIVATE nrgltf)
    target_link_options(nrgltf_wasm PRIVATE
        --no-entry
        -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createNrgltf
        -sENVIRONMENT=web,worker,node -sFILESYSTEM=0
        -sALLOW_MEMORY_GROWTH=1 -sALLOW_TABLE_GROWTH=1
        -sEXPORTED_FUNCTIONS=${nrgltf_exports}
        -sEXPORTED_RUNTIME_METHODS=cwrap,ccall,addFunction,removeFunction,UTF8ToString,stringToNewUTF8,lengthBytesUTF8,getValue,setValue,HEAPU8,HEAPF64,HEAP32)
endif()

if(NRGLTF_BUILD_TESTS)
    enable_testing()
    if(EMSCRIPTEN)
        # the test programs read the Khronos assets from disk, which under Node needs the raw file system
        add_link_options(-sNODERAWFS=1 -sALLOW_MEMORY_GROWTH=1)
        add_test(NAME wasm_module COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} "${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm_module_test.mjs" "$<TARGET_FILE:nrgltf_wasm>")
    endif()
    # the unit tests reach into the library, the other two use only the public C header
    if(NOT BUILD_SHARED_LIBS)
        add_executable(nrgltf_unit_tests tests/unit_tests.cpp)
        target_compile_features(nrgltf_unit_tests PRIVATE cxx_std_23)
        target_include_directories(nrgltf_unit_tests PRIVATE src)
        target_link_libraries(nrgltf_unit_tests PRIVATE nrgltf)
        add_test(NAME unit COMMAND nrgltf_unit_tests)
    endif()

    add_executable(nrgltf_c_api_test tests/c_api_test.c)
    set_target_properties(nrgltf_c_api_test PROPERTIES C_STANDARD 99 C_EXTENSIONS OFF)
    target_link_libraries(nrgltf_c_api_test PRIVATE nrgltf)
    add_test(NAME c_api COMMAND nrgltf_c_api_test)

    add_executable(nrgltf_conformance tests/conformance.cpp)
    target_compile_features(nrgltf_conformance PRIVATE cxx_std_23)
    target_link_libraries(nrgltf_conformance PRIVATE nrgltf)
    if(NRGLTF_CONFORMANCE_ASSETS_DIR)
        add_test(NAME conformance COMMAND nrgltf_conformance "${NRGLTF_CONFORMANCE_ASSETS_DIR}")
    endif()

    # runs the test graphs and scores them by their own pass and fail events
    add_executable(nrgltf_run_assets tests/run_assets.cpp)
    target_compile_features(nrgltf_run_assets PRIVATE cxx_std_23)
    target_link_libraries(nrgltf_run_assets PRIVATE nrgltf simdjson::simdjson)
    if(NRGLTF_CONFORMANCE_ASSETS_DIR)
        add_test(NAME run_assets COMMAND nrgltf_run_assets "${NRGLTF_CONFORMANCE_ASSETS_DIR}"
            --known-failures "${CMAKE_CURRENT_SOURCE_DIR}/tests/known_failures.txt")
    endif()
endif()
