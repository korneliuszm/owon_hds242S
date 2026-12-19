# ESP32-C3 Super Mini inside the HDS25S: BLE (Nordic UART Service) <-> the scope's internal UART, power-managed.
# Build and flash with ../../tools/idf.sh (ESP-IDF 6.1.1); settings in sdkconfig.defaults.
cmake_minimum_required(VERSION 3.16)
set(COMPONENTS main)  # only main and what it REQUIRES: no Wi-Fi in the build
# In git, IDF names the build by `git describe`; a release's `git archive` copy has no git, so the firmware's
# VERSION (src/main.c) as the tag's `vX.Y.Z` (IDF fell back to "1")
if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/../.git")
  file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/../src/main.c" fw_version REGEX "^#define VERSION \"[0-9.]+\"")
  if(NOT fw_version MATCHES "\"([0-9.]+)\"")
    message(FATAL_ERROR "no #define VERSION in src/main.c")
  endif()
  set(PROJECT_VER "v${CMAKE_MATCH_1}")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(ble_bridge)
