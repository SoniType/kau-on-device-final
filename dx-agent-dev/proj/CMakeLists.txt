cmake_minimum_required(VERSION 3.14)
project(audio_hid_pipeline LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(AUDIO_HID_BUILD_TESTS "Build unit tests" ON)

find_package(Threads REQUIRED)
find_library(DXRT_LIBRARY NAMES dxrt REQUIRED PATHS /usr/local/lib)
find_library(FFTW3_LIBRARY NAMES fftw3 REQUIRED)
find_library(
    ASOUND_LIBRARY
    NAMES asound libasound.so.2
    REQUIRED
    PATHS /lib/aarch64-linux-gnu /usr/lib/aarch64-linux-gnu)

set(AUDIO_HID_SOURCES
    src/app_config.cpp
    src/async_inference.cpp
    src/audio_capture.cpp
    src/bottleneck_analyzer.cpp
    src/decision_fsm.cpp
    src/feature_extractor.cpp
    src/hid_protocol.cpp
    src/latency_stats.cpp
    src/pipeline_runner.cpp
    src/power_sensor.cpp
    src/telemetry_collector.cpp
    src/telemetry_logger.cpp
    src/network_hid_client.cpp
    src/uart_hid_client.cpp
    src/usb_hid_gadget.cpp)

add_library(audio_hid_core STATIC ${AUDIO_HID_SOURCES})
target_include_directories(
    audio_hid_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_include_directories(
    audio_hid_core
    SYSTEM PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/alsa)
target_compile_options(
    audio_hid_core PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(
    audio_hid_core
    PUBLIC
        ${DXRT_LIBRARY}
        ${FFTW3_LIBRARY}
        ${ASOUND_LIBRARY}
        Threads::Threads
        m)

add_executable(recognize_bounded apps/recognize_bounded.cpp)
target_link_libraries(recognize_bounded PRIVATE audio_hid_core)

add_executable(recognize_spsc apps/recognize_spsc.cpp)
target_link_libraries(recognize_spsc PRIVATE audio_hid_core)

if(AUDIO_HID_BUILD_TESTS)
    enable_testing()

    add_executable(
        test_core
        tests/test_core.cpp
        src/bottleneck_analyzer.cpp
        src/decision_fsm.cpp
        src/hid_protocol.cpp)
    target_include_directories(test_core PRIVATE include)
    target_compile_options(test_core PRIVATE -Wall -Wextra -Werror -UNDEBUG)
    target_link_libraries(test_core PRIVATE Threads::Threads)
    add_test(NAME core COMMAND test_core)

    add_executable(test_queue_stress tests/test_queue_stress.cpp)
    target_include_directories(test_queue_stress PRIVATE include)
    target_compile_options(
        test_queue_stress PRIVATE -Wall -Wextra -Werror -UNDEBUG)
    target_link_libraries(test_queue_stress PRIVATE Threads::Threads)
    add_test(NAME queue_stress COMMAND test_queue_stress)

    add_executable(
        test_feature_extractor
        tests/test_feature_extractor.cpp
        src/feature_extractor.cpp)
    target_include_directories(test_feature_extractor PRIVATE include)
    target_compile_options(
        test_feature_extractor PRIVATE -Wall -Wextra -Werror -UNDEBUG)
    target_link_libraries(test_feature_extractor PRIVATE ${FFTW3_LIBRARY} m)
    add_test(NAME feature_extractor COMMAND test_feature_extractor)

    add_executable(
        test_telemetry
        tests/test_telemetry.cpp
        src/latency_stats.cpp
        src/power_sensor.cpp
        src/telemetry_collector.cpp)
    target_include_directories(
        test_telemetry PRIVATE include third_party)
    target_compile_options(
        test_telemetry PRIVATE -Wall -Wextra -Werror -UNDEBUG)
    target_link_libraries(
        test_telemetry PRIVATE ${DXRT_LIBRARY} Threads::Threads)
    add_test(NAME telemetry COMMAND test_telemetry)

    add_executable(
        test_latency_stats
        tests/test_latency_stats.cpp
        src/latency_stats.cpp)
    target_include_directories(
        test_latency_stats PRIVATE include third_party)
    target_compile_options(
        test_latency_stats PRIVATE -Wall -Wextra -Werror -UNDEBUG)
    target_link_libraries(test_latency_stats PRIVATE Threads::Threads)
    add_test(NAME latency_stats COMMAND test_latency_stats)

    add_executable(test_network_hid tests/test_network_hid.cpp src/network_hid_client.cpp)
    target_include_directories(test_network_hid PRIVATE include)
    target_compile_options(
        test_network_hid PRIVATE -Wall -Wextra -Werror -UNDEBUG)
    target_link_libraries(test_network_hid PRIVATE Threads::Threads)
    add_test(NAME network_hid COMMAND test_network_hid)
endif()
