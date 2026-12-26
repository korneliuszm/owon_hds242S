# Our gateware's core as a C++ model (gateware/sim/host/, docs/gateware-firmware.md step 2): Verilator turns fh_host.v
# and the rtl/ modules it uses into the library gw_model, rebuilt only when they change. Sets GW_MODEL_SKIP to the
# reason when it can't be built: no Verilator 5 (OSS_CAD_SUITE, SDKs/oss-cad-suite beside Repos, or PATH), or no working
# C++ compiler of the C one's kind and version (the sanitizers' runtimes must match).
set(GW_HOST ${CMAKE_CURRENT_SOURCE_DIR}/../gateware/sim/host)
set(GW_RTL ${CMAKE_CURRENT_SOURCE_DIR}/../gateware/rtl)
set(GW_BUILD_ID 305419902)  # 0x1234567E, as run.py's benches: the model's BUILD registers
set(GW_MODEL_SKIP "")

find_program(GW_VERILATOR verilator HINTS $ENV{OSS_CAD_SUITE}/bin
  ${CMAKE_CURRENT_SOURCE_DIR}/../../../SDKs/oss-cad-suite/bin)
if(NOT GW_VERILATOR)
  set(GW_MODEL_SKIP "no Verilator")
endif()

set(cxx ${CMAKE_CXX_COMPILER})
if(NOT GW_MODEL_SKIP AND NOT cxx)
  get_filename_component(cc_dir ${CMAKE_C_COMPILER} DIRECTORY)
  get_filename_component(cc_name ${CMAKE_C_COMPILER} NAME)
  if(cc_name MATCHES "gcc")
    string(REPLACE "gcc" "g++" cxx_name ${cc_name})
  elseif(cc_name MATCHES "clang")
    string(REPLACE "clang" "clang++" cxx_name ${cc_name})
  else()
    string(REGEX REPLACE "cc$" "c++" cxx_name ${cc_name})
  endif()
  set(cxx ${cc_dir}/${cxx_name})
  if(NOT EXISTS ${cxx})
    set(GW_MODEL_SKIP "no ${cxx_name} beside ${CMAKE_C_COMPILER}")
  endif()
endif()
# A C++ compiler that can't link (or not with the sanitizers) would fail enable_language and the whole configure
if(NOT GW_MODEL_SKIP AND NOT GW_CXX_WORKS)
  set(probe ${CMAKE_CURRENT_BINARY_DIR}/gw_cxx_probe)
  file(WRITE ${probe}/CMakeLists.txt "cmake_minimum_required(VERSION 3.25)\nproject(probe CXX)\n"
    "add_executable(probe probe.cpp)\ntarget_compile_options(probe PRIVATE -fsanitize=address,undefined)\n"
    "target_link_options(probe PRIVATE -fsanitize=address,undefined)\n")
  file(WRITE ${probe}/probe.cpp "#include <vector>\nint main() { return std::vector<int>(1)[0]; }\n")
  execute_process(COMMAND ${CMAKE_COMMAND} -G ${CMAKE_GENERATOR} -S ${probe} -B ${probe}/build
    -DCMAKE_CXX_COMPILER=${cxx} "-DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}" RESULT_VARIABLE cxx_fail OUTPUT_QUIET ERROR_QUIET)
  if(NOT cxx_fail)
    execute_process(COMMAND ${CMAKE_COMMAND} --build ${probe}/build RESULT_VARIABLE cxx_fail OUTPUT_QUIET ERROR_QUIET)
  endif()
  if(NOT cxx_fail)
    set(GW_CXX_WORKS ON CACHE INTERNAL "The C++ compiler for the gateware model links, sanitizers included")
  else()
    set(GW_MODEL_SKIP "${cxx} can't link C++ with the sanitizers")
  endif()
endif()
if(NOT GW_MODEL_SKIP)
  set(CMAKE_CXX_COMPILER ${cxx})
  enable_language(CXX)
  if(NOT CMAKE_CXX_COMPILER_ID STREQUAL CMAKE_C_COMPILER_ID OR
     NOT CMAKE_CXX_COMPILER_VERSION VERSION_EQUAL CMAKE_C_COMPILER_VERSION)
    set(GW_MODEL_SKIP "${CMAKE_CXX_COMPILER} is not ${CMAKE_C_COMPILER}'s C++ compiler")
  endif()
endif()
if(NOT GW_MODEL_SKIP)  # its CMake package wants C++ enabled first
  if(POLICY CMP0144)  # the package caches VERILATOR_ROOT, which a reconfigure's find_package then takes as a root
    cmake_policy(SET CMP0144 NEW)
  endif()
  get_filename_component(vl_prefix ${GW_VERILATOR} DIRECTORY)
  find_package(verilator 5.0 QUIET HINTS ${vl_prefix}/../share/verilator)
  if(NOT verilator_FOUND)
    set(GW_MODEL_SKIP "no Verilator 5 package beside ${GW_VERILATOR}")
  endif()
endif()

if(GW_MODEL_SKIP)
  message(STATUS "gateware model tests skipped: ${GW_MODEL_SKIP}")
  return()
endif()

# Verilator's generated code and runtime build with Verilator's own flags (verilate() adds its -Wno-* list), not
# HOST_FLAGS, and without sanitizers; only our wrapper takes -Wall -Wextra -Werror, Verilator's headers being system
# ones for it (-isystem wins over verilate()'s -I of the same folder). -Wall lints fh_host.v and the rtl/ it uses.
# Two of it (gw_model.h): the design as built, and gw_model_quick, whose MCU milliseconds and panel frame are shorter.
set(GW_QUICK_MS 36125)  # clocks a millisecond: its frame of 326 x 278 pixels of 6 clocks is then the real one's 15.05 ms
set_source_files_properties(${GW_HOST}/gw_model.cpp PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
# verilate() keeps the list of generated files of its first run: with a design grown by a file the link failed
# (2026-12-25). So a changed design is configured again, and without the old list
file(GLOB GW_SOURCES CONFIGURE_DEPENDS ${GW_RTL}/*.v ${GW_RTL}/*.vh ${GW_RTL}/vendor/*.v ${GW_HOST}/*.v)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${GW_SOURCES})
foreach(m gw_model gw_model_quick)
  set(gw_ms 125000)
  set(gw_define "")
  if(NOT m STREQUAL gw_model)
    set(gw_ms ${GW_QUICK_MS})
    set(gw_define "-DQUICK_MS=17'd${gw_ms}")
  endif()
  add_library(${m} STATIC ${GW_HOST}/gw_model.cpp)
  target_compile_definitions(${m} PRIVATE GW_MS_CLOCKS=${gw_ms})
  set(gw_list ${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${m}.dir/Vfh_host.dir/Vfh_host_copy.cmake)
  foreach(f ${GW_SOURCES})
    if(EXISTS ${gw_list} AND ${f} IS_NEWER_THAN ${gw_list})
      file(REMOVE ${gw_list})
    endif()
  endforeach()
  target_include_directories(${m} PUBLIC ${GW_HOST})
  target_include_directories(${m} SYSTEM PRIVATE ${VERILATOR_ROOT}/include ${VERILATOR_ROOT}/include/vltstd)
  verilate(${m} SOURCES ${GW_HOST}/fh_host.v ${GW_HOST}/../models/eg_phy_bram32k.v TOP_MODULE fh_host PREFIX Vfh_host
    VERILATOR_ARGS -Wall --quiet -y ${GW_RTL} -y ${GW_RTL}/vendor -I${GW_RTL}
    -GBUILD=${GW_BUILD_ID} ${gw_define})
endforeach()
