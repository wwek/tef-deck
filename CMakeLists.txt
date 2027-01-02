cmake_minimum_required(VERSION 3.16)
project(tefdeck VERSION 0.1.0 LANGUAGES C CXX)

# MSVC 默认沿用系统代码页（中文 Windows 下为 GBK/CP936），统一启用 /utf-8 防止无 BOM 的 UTF-8 中文注释被误读吞换行
if(MSVC)
    add_compile_options(/utf-8)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(TEFDECK_BUILD_DESKTOP "Build the Dear ImGui + SDL2 desktop app" ON)
option(TEFDECK_BUILD_TESTS "Build host unit tests" ON)
set(TEF_DECK_VERSION "${PROJECT_VERSION}" CACHE STRING "Application display version")

find_package(Threads REQUIRED)

set(FT8_LIB_SOURCES
    third_party/ft8_lib/ft8/constants.c
    third_party/ft8_lib/ft8/crc.c
    third_party/ft8_lib/ft8/decode.c
    third_party/ft8_lib/ft8/encode.c
    third_party/ft8_lib/ft8/ldpc.c
    third_party/ft8_lib/ft8/message.c
    third_party/ft8_lib/ft8/text.c
    third_party/ft8_lib/fft/kiss_fft.c
    third_party/ft8_lib/fft/kiss_fftr.c
    third_party/ft8_lib/common/monitor.c
)

set(SHINE_SOURCES
    third_party/shine/bitstream.c
    third_party/shine/huffman.c
    third_party/shine/info.c
    third_party/shine/kernels.c
    third_party/shine/kernels_arm.c
    third_party/shine/kernels_x86.c
    third_party/shine/l3bitstream.c
    third_party/shine/l3loop.c
    third_party/shine/l3mdct.c
    third_party/shine/l3subband.c
    third_party/shine/layer3.c
    third_party/shine/precomputed_tables.c
    third_party/shine/psy.c
    third_party/shine/resample.c
    third_party/shine/reservoir.c
    third_party/shine/tables.c
)

add_library(tefdeck_core STATIC
    core/src/protocol/protocol.cpp
    core/src/protocol/rds.cpp
    core/src/io/serial_transport.cpp
    core/src/io/queue_transport.cpp
    core/src/io/tcp_transport.cpp
    core/src/engine/controller.cpp
    core/src/engine/console_engine.cpp
    core/src/engine/callsign_lookup.cpp
    core/src/engine/favorites.cpp
    core/src/engine/server_profiles.cpp
    core/src/engine/operating_mode.cpp
    core/src/engine/signal_routing.cpp
    core/src/engine/spectrum_routing.cpp
    core/src/engine/update_checker.cpp
    core/src/engine/radio_map.cpp
    core/src/engine/decode_log_exporter.cpp
    core/src/engine/wefax_scheduler.cpp
    core/src/dsp/iq_demodulator.cpp
    core/src/dsp/spectrum.cpp
    core/src/dsp/dsp_ring_iq.cpp
    core/src/audio/audio_engine.cpp
    core/src/audio/audio_pipeline.cpp
    core/src/audio/audio_prefs.cpp
    core/src/audio/net_audio_receiver.cpp
    core/src/audio/recorder.cpp
    core/src/decode/decoder.cpp
    third_party/miniaudio/miniaudio_impl.cpp
    ${FT8_LIB_SOURCES}
    ${SHINE_SOURCES}
)
target_include_directories(tefdeck_core
    PUBLIC core/include
    PRIVATE third_party third_party/miniaudio third_party/ft8_lib third_party/shine
)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    set_source_files_properties(third_party/miniaudio/miniaudio_impl.cpp PROPERTIES COMPILE_FLAGS "-w")
    set_source_files_properties(${FT8_LIB_SOURCES} PROPERTIES COMPILE_FLAGS "-w" COMPILE_DEFINITIONS "FT8_LIB_SILENT")
    set_source_files_properties(${SHINE_SOURCES} PROPERTIES COMPILE_FLAGS "-w")
endif()
target_compile_definitions(tefdeck_core PUBLIC NOMINMAX TEF_DECK_VERSION="${TEF_DECK_VERSION}")
target_link_libraries(tefdeck_core PUBLIC Threads::Threads)
if(APPLE)
    target_link_libraries(tefdeck_core PUBLIC
        "-framework CoreFoundation"
        "-framework CoreAudio"
        "-framework AudioToolbox"
    )
elseif(WIN32)
    target_link_libraries(tefdeck_core PUBLIC ole32 uuid winmm ws2_32 winhttp shell32 advapi32)
else()
    target_link_libraries(tefdeck_core PUBLIC ${CMAKE_DL_LIBS} m)
endif()

add_executable(tefdeck_cli
    app/cli_main.cpp
    app/cli.cpp
)
target_include_directories(tefdeck_cli PRIVATE app)
target_link_libraries(tefdeck_cli PRIVATE tefdeck_core)

if(TEFDECK_BUILD_DESKTOP)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(SDL2_PC IMPORTED_TARGET sdl2)
    endif()
    if(TARGET PkgConfig::SDL2_PC)
        set(TEFDECK_SDL2_TARGET PkgConfig::SDL2_PC)
    else()
        find_package(SDL2 REQUIRED)
        if(TARGET SDL2::SDL2)
            set(TEFDECK_SDL2_TARGET SDL2::SDL2)
        else()
            set(TEFDECK_SDL2_TARGET ${SDL2_LIBRARIES})
        endif()
    endif()
    find_package(OpenGL REQUIRED)

    add_library(tefdeck_imgui STATIC
        third_party/imgui/imgui.cpp
        third_party/imgui/imgui_draw.cpp
        third_party/imgui/imgui_tables.cpp
        third_party/imgui/imgui_widgets.cpp
        third_party/imgui/backends/imgui_impl_sdl2.cpp
        third_party/imgui/backends/imgui_impl_opengl3.cpp
    )
    target_include_directories(tefdeck_imgui PUBLIC
        third_party/imgui
        third_party/imgui/backends
        ${TEFDECK_SDL2_TARGET}
    )
    target_link_libraries(tefdeck_imgui PUBLIC ${TEFDECK_SDL2_TARGET} OpenGL::GL)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(tefdeck_imgui PRIVATE -w)
    endif()

    set(TEF_DESKTOP_SOURCES
        app/main.cpp
        app/app.cpp
        app/cli.cpp
    )
    if(WIN32)
        list(APPEND TEF_DESKTOP_SOURCES app/tefdeck.rc)
    elseif(APPLE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/tefdeck.icns")
        set(TEF_MACOS_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/tefdeck.icns")
        set_source_files_properties("${TEF_MACOS_ICON}" PROPERTIES
            MACOSX_PACKAGE_LOCATION "Resources"
        )
        list(APPEND TEF_DESKTOP_SOURCES "${TEF_MACOS_ICON}")
    endif()

    add_executable(tefdeck ${TEF_DESKTOP_SOURCES})
    target_include_directories(tefdeck PRIVATE app)
    target_link_libraries(tefdeck PRIVATE tefdeck_core tefdeck_imgui ${TEFDECK_SDL2_TARGET} OpenGL::GL)
    if(WIN32)
        # Build GUI subsystem executable (no console window) while keeping portable
        # main() entry point without linking SDL2main. Keep tefdeck_cli as CONSOLE.
        set_target_properties(tefdeck PROPERTIES WIN32_EXECUTABLE TRUE)
        target_compile_definitions(tefdeck PRIVATE SDL_MAIN_HANDLED)
        if(MSVC)
            target_link_options(tefdeck PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
        elseif(MINGW)
            target_link_options(tefdeck PRIVATE -mwindows)
        endif()
    endif()
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(tefdeck PRIVATE -Wno-nontrivial-memcall)
    endif()
    if(APPLE)
        # SDL2 uses Cocoa; pkg-config normally adds these, keep explicit for static builds.
        target_link_libraries(tefdeck PRIVATE "-framework Cocoa" "-framework IOKit" "-framework CoreVideo")
        set_target_properties(tefdeck PROPERTIES
            MACOSX_BUNDLE_ICON_FILE "tefdeck.icns"
        )
    endif()
endif()

if(TEFDECK_BUILD_TESTS)
    enable_testing()
    add_executable(tefdeck_tests tests/test_main.cpp)
    target_include_directories(tefdeck_tests PRIVATE third_party/ft8_lib)
    target_compile_definitions(tefdeck_tests PRIVATE TEF_DECK_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(tefdeck_tests PRIVATE tefdeck_core)
    add_test(NAME tefdeck_core_tests COMMAND tefdeck_tests)
    add_test(NAME tefdeck_cli_help COMMAND tefdeck_cli --help)
endif()
