cmake_minimum_required(VERSION 3.22.1)
project(tef_console_android LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../..")
set(CORE_ROOT "${REPO_ROOT}/core")
set(THIRD_PARTY "${REPO_ROOT}/third_party")

set(FT8_LIB_SOURCES
    ${THIRD_PARTY}/ft8_lib/ft8/constants.c
    ${THIRD_PARTY}/ft8_lib/ft8/crc.c
    ${THIRD_PARTY}/ft8_lib/ft8/decode.c
    ${THIRD_PARTY}/ft8_lib/ft8/encode.c
    ${THIRD_PARTY}/ft8_lib/ft8/ldpc.c
    ${THIRD_PARTY}/ft8_lib/ft8/message.c
    ${THIRD_PARTY}/ft8_lib/ft8/text.c
    ${THIRD_PARTY}/ft8_lib/fft/kiss_fft.c
    ${THIRD_PARTY}/ft8_lib/fft/kiss_fftr.c
    ${THIRD_PARTY}/ft8_lib/common/monitor.c
)
set_source_files_properties(${FT8_LIB_SOURCES} PROPERTIES COMPILE_FLAGS "-w" COMPILE_DEFINITIONS "FT8_LIB_SILENT")

add_library(tef_console_jni SHARED
    tef_console_jni.cpp
    ${CORE_ROOT}/src/protocol/protocol.cpp
    ${CORE_ROOT}/src/protocol/rds.cpp
    ${CORE_ROOT}/src/io/queue_transport.cpp
    ${CORE_ROOT}/src/io/serial_transport.cpp
    ${CORE_ROOT}/src/io/tcp_transport.cpp
    ${CORE_ROOT}/src/engine/controller.cpp
    ${CORE_ROOT}/src/engine/callsign_lookup.cpp
    ${CORE_ROOT}/src/engine/favorites.cpp
    ${CORE_ROOT}/src/engine/server_profiles.cpp
    ${CORE_ROOT}/src/engine/operating_mode.cpp
    ${CORE_ROOT}/src/dsp/spectrum.cpp
    ${CORE_ROOT}/src/audio/audio_pipeline.cpp
    ${CORE_ROOT}/src/audio/audio_prefs.cpp
    ${CORE_ROOT}/src/audio/recorder.cpp
    ${CORE_ROOT}/src/decode/decoder.cpp
    ${FT8_LIB_SOURCES}
)

target_include_directories(tef_console_jni PRIVATE
    ${CORE_ROOT}/include
    ${THIRD_PARTY}
    ${THIRD_PARTY}/ft8_lib
)
target_compile_options(tef_console_jni PRIVATE -Wall -Wextra)
target_link_libraries(tef_console_jni PRIVATE android log)
