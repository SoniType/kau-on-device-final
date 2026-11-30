cmake_minimum_required(VERSION 3.13)

if(DEFINED ENV{PICO_SDK_PATH})
    include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)
    project(pico_hid_bridge C CXX ASM)
    pico_sdk_init()

    add_executable(pico_hid_bridge main.c bridge_logic.c usb_descriptors.c)
    target_include_directories(pico_hid_bridge PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(
        pico_hid_bridge PRIVATE
        pico_stdlib hardware_uart hardware_watchdog tinyusb_device tinyusb_board)
    pico_enable_stdio_usb(pico_hid_bridge 0)
    pico_enable_stdio_uart(pico_hid_bridge 0)
    pico_add_extra_outputs(pico_hid_bridge)
else()
    project(pico_hid_bridge_host C)
    add_executable(test_bridge_logic test_bridge_logic.c bridge_logic.c)
    target_include_directories(test_bridge_logic PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(test_bridge_logic PRIVATE -Wall -Wextra -Werror -UNDEBUG)
    enable_testing()
    add_test(NAME bridge_logic COMMAND test_bridge_logic)
endif()
