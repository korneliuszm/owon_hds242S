# Our gateware's core as a C++ model (gateware/sim/host/, docs/gateware-firmware.md step 2): Verilator turns fh_host.v
# and the rtl/ modules it uses into the library gw_model, rebuilt only when they change. Sets GW_MODEL_SKIP to the
# reason when it can't be built: no Verilator 5 (OSS_CAD_SUITE, SDKs/oss-cad-suite beside Repos, or PATH), or no working
# C++ compiler of the C one's kind and version (the sanitizers' runtimes must match).
set(GW_HOST ${CMAKE_CURRENT_SOURCE_DIR}/../gateware/sim/host)
set(GW_RTL ${CMAKE_CURRENT_SOURCE_DIR}/../gateware/rtl)
set(GW_BUILD_ID 305419902)  # 0x1234567E, as run.py's benches: the model's BUILD registers
set(GW_MODEL_SKIP "")

# clang makes Verilator's code about 1.5 times faster with a profile (docs/development.md "The model's profile"). Kept in
# GW_PROFILE_DIR by design, Verilator, compiler and this file; GW_PROFILE_RECORD: a build that records them (gw_profile)
set(GW_PROFILE_DIR "" CACHE PATH "Profiles of the gateware model for clang; empty: none")
option(GW_PROFILE_RECORD "Build the gateware model to record its profiles into GW_PROFILE_DIR" OFF)
option(GW_MODEL_ALL "Build the gateware model and its tests' programs with all the others, not only by name" ON)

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

# What each model is trained on, the test's program and its arguments, one or more; a model without a line has no profile
set(gw_train_gw_model "test_gw_harness")
set(gw_train_gw_model_quick "test_gw_zoom_quick tref" "test_gw_serial_quick refused")

set(gw_profile "")
set(gw_profiles "")
if(GW_PROFILE_DIR AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  execute_process(COMMAND ${GW_VERILATOR} --version OUTPUT_VARIABLE gw_key)
  string(APPEND gw_key "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION} ${CMAKE_SYSTEM_PROCESSOR}\n")
  foreach(f ${CMAKE_CURRENT_LIST_FILE} ${GW_SOURCES} ${GW_HOST}/../models/eg_phy_bram32k.v)
    file(SHA256 ${f} gw_hash)
    get_filename_component(f ${f} NAME)
    string(APPEND gw_key "${f} ${gw_hash}\n")
  endforeach()
  string(SHA256 gw_key "${gw_key}")
  string(SUBSTRING ${gw_key} 0 16 gw_key)
  set(gw_profile ${GW_PROFILE_DIR}/${gw_key})
  execute_process(COMMAND ${CMAKE_CXX_COMPILER} --print-prog-name=llvm-profdata OUTPUT_VARIABLE gw_profdata
    OUTPUT_STRIP_TRAILING_WHITESPACE)
elseif(GW_PROFILE_DIR)
  message(STATUS "gateware model: no profile, ${CMAKE_CXX_COMPILER_ID} isn't clang")
endif()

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
  if(NOT GW_MODEL_ALL)
    set_target_properties(${m} PROPERTIES EXCLUDE_FROM_ALL ON)
  endif()

  if(NOT gw_profile OR NOT gw_train_${m})
    continue()
  endif()
  set(gw_file ${gw_profile}/${m}.profdata)
  get_target_property(gw_generated ${m} SOURCES)
  list(FILTER gw_generated INCLUDE REGEX "/Vfh_host\\.dir/")
  if(GW_PROFILE_RECORD)
    set_property(SOURCE ${gw_generated} APPEND PROPERTY COMPILE_OPTIONS -fprofile-generate)
    target_link_options(${m} INTERFACE -fprofile-generate)
    set(gw_raws "")
    foreach(run ${gw_train_${m}})
      list(LENGTH gw_raws n)
      set(raw ${CMAKE_CURRENT_BINARY_DIR}/${m}_${n}.profraw)
      separate_arguments(run)
      list(POP_FRONT run exe)
      add_custom_command(OUTPUT ${raw} COMMAND ${CMAKE_COMMAND} -E env LLVM_PROFILE_FILE=${raw}
        python3 -c "import subprocess, sys; sys.exit(subprocess.run(sys.argv[1:], timeout=300).returncode)"
        $<TARGET_FILE:${exe}> ${run} DEPENDS ${exe} VERBATIM)
      list(APPEND gw_raws ${raw})
    endforeach()
    # Renamed when complete: a file there is always a whole one
    add_custom_command(OUTPUT ${gw_file} COMMAND ${CMAKE_COMMAND} -E make_directory ${gw_profile}
      COMMAND ${gw_profdata} merge -o ${gw_file}.new ${gw_raws} COMMAND ${CMAKE_COMMAND} -E rename ${gw_file}.new ${gw_file}
      DEPENDS ${gw_raws} VERBATIM)
    list(APPEND gw_profiles ${gw_file})
  elseif(EXISTS ${gw_file})
    set_property(SOURCE ${gw_generated} APPEND PROPERTY COMPILE_OPTIONS -fprofile-use=${gw_file})
    message(STATUS "gateware model: ${m} with its profile ${gw_file}")
  else()
    message(STATUS "gateware model: ${m} has no profile yet: ${gw_file}")
  endif()
endforeach()
if(gw_profiles)
  add_custom_target(gw_profile DEPENDS ${gw_profiles})
endif()
