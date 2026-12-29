cmake_minimum_required(VERSION 3.22.1)
project(tef_console_android LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../..")
set(CORE_ROOT "${REPO_ROOT}/core")
set(THIRD_PARTY "${REPO_ROOT}/third_party")

add_library(tef_console_jni SHARED
    tef_console_jni.cpp
    ${CORE_ROOT}/src/protocol/protocol.cpp
    ${CORE_ROOT}/src/protocol/rds.cpp
    ${CORE_ROOT}/src/io/queue_transport.cpp
    ${CORE_ROOT}/src/io/serial_transport.cpp
    ${CORE_ROOT}/src/engine/controller.cpp
    ${CORE_ROOT}/src/engine/operating_mode.cpp
    ${CORE_ROOT}/src/dsp/spectrum.cpp
    ${CORE_ROOT}/src/audio/recorder.cpp
    ${CORE_ROOT}/src/decode/decoder.cpp
)

target_include_directories(tef_console_jni PRIVATE
    ${CORE_ROOT}/include
    ${THIRD_PARTY}
)
target_compile_options(tef_console_jni PRIVATE -Wall -Wextra)
target_link_libraries(tef_console_jni PRIVATE android log)
