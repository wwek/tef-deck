cmake_minimum_required(VERSION 3.22.1)
project(tefdeck_android LANGUAGES C CXX)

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

set(SHINE_SOURCES
    ${THIRD_PARTY}/shine/bitstream.c
    ${THIRD_PARTY}/shine/huffman.c
    ${THIRD_PARTY}/shine/info.c
    ${THIRD_PARTY}/shine/kernels.c
    ${THIRD_PARTY}/shine/kernels_arm.c
    ${THIRD_PARTY}/shine/kernels_x86.c
    ${THIRD_PARTY}/shine/l3bitstream.c
    ${THIRD_PARTY}/shine/l3loop.c
    ${THIRD_PARTY}/shine/l3mdct.c
    ${THIRD_PARTY}/shine/l3subband.c
    ${THIRD_PARTY}/shine/layer3.c
    ${THIRD_PARTY}/shine/precomputed_tables.c
    ${THIRD_PARTY}/shine/psy.c
    ${THIRD_PARTY}/shine/resample.c
    ${THIRD_PARTY}/shine/reservoir.c
    ${THIRD_PARTY}/shine/tables.c
)
set_source_files_properties(${SHINE_SOURCES} PROPERTIES COMPILE_FLAGS "-w")

add_library(tefdeck_jni SHARED
    tefdeck_jni.cpp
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
    ${CORE_ROOT}/src/engine/signal_routing.cpp
    ${CORE_ROOT}/src/engine/spectrum_routing.cpp
    ${CORE_ROOT}/src/engine/radio_map.cpp
    ${CORE_ROOT}/src/engine/decode_log_exporter.cpp
    ${CORE_ROOT}/src/engine/wefax_scheduler.cpp
    ${CORE_ROOT}/src/dsp/iq_demodulator.cpp
    ${CORE_ROOT}/src/dsp/spectrum.cpp
    ${CORE_ROOT}/src/dsp/dsp_ring_iq.cpp
    ${CORE_ROOT}/src/audio/audio_pipeline.cpp
    ${CORE_ROOT}/src/audio/audio_prefs.cpp
    ${CORE_ROOT}/src/audio/net_audio_receiver.cpp
    ${CORE_ROOT}/src/audio/recorder.cpp
    ${CORE_ROOT}/src/decode/decoder.cpp
    ${FT8_LIB_SOURCES}
    ${SHINE_SOURCES}
)

target_include_directories(tefdeck_jni PRIVATE
    ${CORE_ROOT}/include
    ${THIRD_PARTY}
    ${THIRD_PARTY}/ft8_lib
    ${THIRD_PARTY}/shine
)
target_compile_options(tefdeck_jni PRIVATE -Wall -Wextra)
target_link_libraries(tefdeck_jni PRIVATE android log)
