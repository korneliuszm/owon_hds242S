# The I2C bus on a debug probe's leads (README.md): cmake -S bench/i2c-source -B build/i2c-source && cmake --build build/i2c-source
cmake_minimum_required(VERSION 3.25)

set(PICO_BOARD waveshare_rp2040_zero)
if(NOT PICO_SDK_PATH)
  set(PICO_SDK_PATH $ENV{PICO_SDK_PATH})
endif()
if(NOT PICO_SDK_PATH)
  message(FATAL_ERROR "set PICO_SDK_PATH to the pico-sdk (README.md)")
endif()
include(${PICO_SDK_PATH}/pico_sdk_init.cmake)
project(i2c_source C CXX ASM)
if(NOT PICO_SDK_VERSION_STRING STREQUAL "2.3.1")
  message(FATAL_ERROR "built and checked with pico-sdk 2.3.1, this is ${PICO_SDK_VERSION_STRING}")
endif()
if(NOT CMAKE_C_COMPILER_VERSION VERSION_GREATER_EQUAL 15.3 OR NOT CMAKE_C_COMPILER_VERSION VERSION_LESS 15.4)
  message(FATAL_ERROR "this repo's ARM compiler is Arm GNU 15.3.Rel2, not ${CMAKE_C_COMPILER_VERSION}: set PICO_TOOLCHAIN_PATH")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

add_executable(i2c_source main.c command.c pattern.c)
pico_generate_pio_header(i2c_source ${CMAKE_CURRENT_LIST_DIR}/bus.pio)
pico_set_binary_type(i2c_source no_flash)
pico_enable_stdio_usb(i2c_source 1)
pico_enable_stdio_uart(i2c_source 0)
target_link_libraries(i2c_source PRIVATE pico_stdlib hardware_pio hardware_dma hardware_watchdog)
target_compile_definitions(i2c_source PRIVATE
  USBD_MANUFACTURER="FreeHDS"
  USBD_PRODUCT="FreeHDS I2C source"         # tools/host/i2cbench.py finds the port by it
  PICO_STACK_SIZE=0x1000                    # a parsed script lies on it
  PICO_XOSC_STARTUP_DELAY_MULTIPLIER=64)    # the RP2040-Zero's crystal starts slowly (yapicoprobe has the same)
set_source_files_properties(main.c command.c pattern.c PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
add_custom_command(TARGET i2c_source POST_BUILD VERBATIM
  COMMAND Python3::Interpreter ${CMAKE_CURRENT_LIST_DIR}/check_ram.py $<TARGET_FILE:i2c_source>)
pico_add_extra_outputs(i2c_source)
