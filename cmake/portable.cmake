# macOS (OpenGL 4.1) and web (WebGL2 through Emscripten).

if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_program(GLSLANG glslang REQUIRED NO_CMAKE_FIND_ROOT_PATH)
find_program(SPIRV_CROSS spirv-cross REQUIRED NO_CMAKE_FIND_ROOT_PATH)

if (EMSCRIPTEN)
    set(KING_GLSL_TARGET es300)
else()
    set(KING_GLSL_TARGET gl410)
endif()

set(KING_SHADERS ${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/pbr_test.hlsl ${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/overlay.hlsl ${KING_CAMPUS_SHADERS})
set(KING_SHADER_TABLE ${CMAKE_CURRENT_BINARY_DIR}/shader_table.cpp)

add_custom_command(
    OUTPUT ${KING_SHADER_TABLE}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/build_shaders.py
            --glslang ${GLSLANG} --spirv-cross ${SPIRV_CROSS} --target ${KING_GLSL_TARGET}
            --out ${KING_SHADER_TABLE} ${KING_SHADERS}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/build_shaders.py ${KING_SHADERS}
    COMMENT "Translating HLSL to GLSL (${KING_GLSL_TARGET})"
    VERBATIM
)

add_executable(King
    ${KING_ENGINE_SOURCES}
    ${KING_CAMPUS_SOURCES}
    ${KING_SHADER_TABLE}
    src/platform/gl/d3d11_gl.cpp
    src/platform/gl/d3dcompiler_gl.cpp
    src/platform/windows_compat.cpp
    src/platform/image_io.cpp
)

# src/platform/include stands in for the Windows SDK headers.
target_include_directories(King PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/gl
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_options(King PRIVATE -fno-strict-aliasing)

if (KING_CAMPUS_SOURCES)
    target_compile_definitions(King PRIVATE KING_HAS_CAMPUS)
endif()

if (EMSCRIPTEN)
    target_sources(King PRIVATE src/platform/window_web.cpp)
    set_target_properties(King PROPERTIES
        OUTPUT_NAME king
        SUFFIX .js
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/web
    )
    target_link_options(King PRIVATE
        -sMIN_WEBGL_VERSION=2
        -sMAX_WEBGL_VERSION=2
        -sALLOW_MEMORY_GROWTH=1
        -sENVIRONMENT=web
        -sEXIT_RUNTIME=0
        # Names are left alone: the minifier and this Binaryen disagree about them.
        -g3
        -sSTACK_SIZE=1MB
        # The browser decodes the pictures as the files are preloaded.
        --use-preload-plugins
        "SHELL:--preload-file ${CMAKE_CURRENT_SOURCE_DIR}/assets/campus@/assets/campus"
    )
    # -g3 also writes names and line tables into the module, about half of its size.
    add_custom_command(TARGET King POST_BUILD
        COMMAND ${EMSCRIPTEN_ROOT_PATH}/emstrip ${CMAKE_CURRENT_SOURCE_DIR}/web/king.wasm
        VERBATIM)
else()
    find_package(SDL3 REQUIRED CONFIG)
    find_library(OPENGL_FRAMEWORK OpenGL REQUIRED)
    target_sources(King PRIVATE src/platform/window_sdl.cpp)
    target_link_libraries(King PRIVATE SDL3::SDL3 ${OPENGL_FRAMEWORK})
    if (APPLE)
        # Picture decoding and PNG writing.
        target_link_libraries(King PRIVATE "-framework ImageIO" "-framework CoreGraphics" "-framework CoreFoundation")
    endif()
endif()

add_executable(test_dxmath EXCLUDE_FROM_ALL tests/test_dxmath.cpp)
target_include_directories(test_dxmath PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/include)
