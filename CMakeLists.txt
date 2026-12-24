cmake_minimum_required(VERSION 3.20)

project(LaglessLumo
    VERSION 0.1.0
    DESCRIPTION "A simple, low-latency viewer for HDMI capture cards on Windows"
    LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "Lagless Lumo is a Windows application (Media Foundation, WASAPI, Direct3D 11).")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Link the C++ runtime statically so the .exe runs without installing
# the Visual C++ Redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Shader sources are built into the .exe (see cmake/embed_files.cmake), so
# it still runs on its own with no files next to it.
set(LUMO_EMBEDDED_FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/frame_gen.hlsl
    ${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/fsr1.hlsl
    ${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/motion.hlsl
    ${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/restore.hlsl
    ${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/unstretch.hlsl
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fsr1/ffx_a.h
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fsr1/ffx_fsr1.h
)
set(LUMO_EMBEDDED_CPP ${CMAKE_CURRENT_BINARY_DIR}/generated/embedded_files.cpp)
string(REPLACE ";" "|" LUMO_EMBEDDED_ARG "${LUMO_EMBEDDED_FILES}")
add_custom_command(
    OUTPUT ${LUMO_EMBEDDED_CPP}
    COMMAND ${CMAKE_COMMAND} -DOUTPUT=${LUMO_EMBEDDED_CPP} -DFILES=${LUMO_EMBEDDED_ARG}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_files.cmake
    DEPENDS ${LUMO_EMBEDDED_FILES} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_files.cmake
    COMMENT "Building the shader sources into the app"
    VERBATIM)

# The shaders are also compiled now, by a small tool that runs during the
# build. Otherwise the live picture would freeze for about 14 seconds the
# first time Smooth mode is turned on. Turn this off if the build can't run
# the programs it makes; the app then compiles the shaders itself.
if(CMAKE_CROSSCOMPILING)
    set(LUMO_PRECOMPILE_DEFAULT OFF)
else()
    set(LUMO_PRECOMPILE_DEFAULT ON)
endif()
option(LUMO_PRECOMPILE_SHADERS "Compile the shaders while building" ${LUMO_PRECOMPILE_DEFAULT})
if(LUMO_PRECOMPILE_SHADERS)
    add_executable(LumoShaderCompiler
        tools/compile_shaders/main.cpp
        src/compiled_shaders.h
        src/no_compiled_shaders.cpp
        src/shader_compile.cpp
        src/shader_compile.h
        ${LUMO_EMBEDDED_CPP}
    )
    target_include_directories(LumoShaderCompiler PRIVATE src)
    target_compile_definitions(LumoShaderCompiler PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    if(MSVC)
        target_compile_options(LumoShaderCompiler PRIVATE /W4 /permissive- /utf-8)
    else()
        target_link_options(LumoShaderCompiler PRIVATE -static)
    endif()
    target_link_libraries(LumoShaderCompiler PRIVATE d3dcompiler)

    set(LUMO_COMPILED_CPP ${CMAKE_CURRENT_BINARY_DIR}/generated/compiled_shaders.cpp)
    add_custom_command(
        OUTPUT ${LUMO_COMPILED_CPP}
        COMMAND LumoShaderCompiler compiled_shaders.cpp
        DEPENDS LumoShaderCompiler
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/generated
        COMMENT "Compiling the shaders"
        VERBATIM)
else()
    set(LUMO_COMPILED_CPP src/no_compiled_shaders.cpp)
endif()

add_executable(LaglessLumo WIN32
    src/main.cpp
    src/app.cpp
    src/app.h
    src/audio_passthrough.cpp
    src/audio_passthrough.h
    src/crash_report.cpp
    src/crash_report.h
    src/compiled_shaders.h
    src/device_info.cpp
    src/device_info.h
    src/embedded_files.h
    src/frame_gen.cpp
    src/frame_gen.h
    src/frame_gen_logic.cpp
    src/frame_gen_logic.h
    src/frame_copy.cpp
    src/frame_copy.h
    src/hotkeys.cpp
    src/hotkeys.h
    src/log.cpp
    src/log.h
    src/native_grid.cpp
    src/native_grid.h
    src/options.cpp
    src/options.h
    src/overlay.cpp
    src/overlay.h
    src/paths.cpp
    src/paths.h
    src/recorder.cpp
    src/recorder.h
    src/resource.h
    src/app.rc
    src/renderer.cpp
    src/renderer.h
    src/settings.cpp
    src/settings.h
    src/screenshot.cpp
    src/screenshot.h
    src/self_test.cpp
    src/self_test.h
    src/shader_compile.cpp
    src/shader_compile.h
    src/restorer.cpp
    src/unstretch.cpp
    src/unstretch.h
    src/upscaler.cpp
    src/upscaler.h
    src/video_capture.cpp
    src/video_capture.h
    ${LUMO_EMBEDDED_CPP}
    ${LUMO_COMPILED_CPP}
)
target_include_directories(LaglessLumo PRIVATE src)

target_compile_definitions(LaglessLumo PRIVATE
    UNICODE _UNICODE
    WIN32_LEAN_AND_MEAN NOMINMAX
    _WIN32_WINNT=0x0A00 WINVER=0x0A00
    LUMO_VERSION="${PROJECT_VERSION}"
)

if(MSVC)
    target_compile_options(LaglessLumo PRIVATE /W4 /permissive- /utf-8 /MP)
else()
    target_compile_options(LaglessLumo PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
    target_link_options(LaglessLumo PRIVATE -municode -static)
endif()

target_link_libraries(LaglessLumo PRIVATE
    d3d11 dxgi d3dcompiler d2d1 dwrite
    mfplat mf mfreadwrite mfuuid
    ole32 oleaut32 uuid
    avrt cfgmgr32 dwmapi shell32 user32 winmm windowscodecs
)

set_target_properties(LaglessLumo PROPERTIES OUTPUT_NAME "LaglessLumo")

# Tests for Smooth mode's decisions. Plain C++, so they also build and run
# on any computer: cmake --build build --target LaglessLumoTests
add_executable(LaglessLumoTests
    tests/frame_gen_logic_test.cpp
    src/frame_gen_logic.cpp
    src/frame_gen_logic.h
)
if(MSVC)
    target_compile_options(LaglessLumoTests PRIVATE /W4 /permissive- /utf-8)
else()
    target_link_options(LaglessLumoTests PRIVATE -static)
endif()
enable_testing()
add_test(NAME SmoothModeLogic COMMAND LaglessLumoTests)

# The stretch analyzer (tools/analyze): an offline tool that checks
# screenshots.
add_executable(LumoAnalyze
    tools/analyze/main.cpp
    src/frame_gen_logic.cpp
    src/frame_gen_logic.h
    src/native_grid.cpp
    src/native_grid.h
)
target_compile_definitions(LumoAnalyze PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(LumoAnalyze PRIVATE ole32 uuid windowscodecs)
if(MSVC)
    target_compile_options(LumoAnalyze PRIVATE /W4 /permissive- /utf-8)
else()
    target_link_options(LumoAnalyze PRIVATE -municode -static)
endif()

add_executable(NativeGridTests
    tests/native_grid_test.cpp
    src/native_grid.cpp
    src/native_grid.h
)
if(MSVC)
    target_compile_options(NativeGridTests PRIVATE /W4 /permissive- /utf-8)
else()
    target_link_options(NativeGridTests PRIVATE -static)
endif()
# In groups, so ctest --parallel can run them side by side.
foreach(group bilinear filters native overlay twice-584 twice-684 twice-720 twice-778 twice-hud live)
    add_test(NAME NativeGrid.${group} COMMAND NativeGridTests ${group})
endforeach()
