# Host unit tests for the hardware-free code, built with the host compiler (no ARM toolchain):
#   cmake -S tests -B build-host && cmake --build build-host && ctest --test-dir build-host --output-on-failure
cmake_minimum_required(VERSION 3.25)
project(openhds_host_tests C)
enable_testing()

set(HOST_FLAGS -Wall -Wextra -Werror -fsanitize=address,undefined -ffp-contract=off)
# Every target: optimised (the suite runs in less than half the time, review section 5), and a sanitizer report fails
add_compile_options(-O2 -fno-sanitize-recover=all)
# The board, as in the firmware build (src/layout.h): -DFREEHDS_BOARD=HDS242S_V12 tests the newer HDS242S board
set(FREEHDS_BOARD HDS25S CACHE STRING "Board: HDS25S or HDS242S_V12")
if(FREEHDS_BOARD STREQUAL "HDS242S_V12")
  add_compile_definitions(BOARD_HDS242S_V12)
elseif(NOT FREEHDS_BOARD STREQUAL "HDS25S")
  message(FATAL_ERROR "FREEHDS_BOARD=${FREEHDS_BOARD}: HDS25S or HDS242S_V12")
endif()
# Every test: Linux (CI) needs libm named. macOS links it anyway, and its linker warns of the second one gw_model brings
if(NOT APPLE)
  link_libraries(m)
endif()

add_executable(test_scpi test_scpi.c stock_fmt.c ../src/scpi.c ../src/oscfmt.c)
target_include_directories(test_scpi PRIVATE ../src)
target_compile_options(test_scpi PRIVATE ${HOST_FLAGS})
target_link_options(test_scpi PRIVATE -fsanitize=address,undefined)
set_target_properties(test_scpi PROPERTIES C_STANDARD 11)
add_test(NAME scpi COMMAND test_scpi)

# handoff.c, included by the test: the vector check, the detach wait and its cap on a fake cycle counter
add_executable(test_handoff test_handoff.c)
target_include_directories(test_handoff PRIVATE ../src)
target_compile_options(test_handoff PRIVATE ${HOST_FLAGS})
target_link_options(test_handoff PRIVATE -fsanitize=address,undefined)
set_target_properties(test_handoff PROPERTIES C_STANDARD 11)
add_test(NAME handoff COMMAND test_handoff)

# meterfmt.c and meter_scpi.c, the latter against a fake meter.c (fake_meter in test_meter.c)
add_executable(test_meter test_meter.c ../src/meterfmt.c ../src/meter_scpi.c ../src/scpi.c
  ../src/battery.c)
target_include_directories(test_meter PRIVATE ../src)
target_compile_options(test_meter PRIVATE -Wall -Wextra -Werror -fsanitize=address,undefined)
target_compile_definitions(test_meter PRIVATE BATTERY_HOST_TEST FLASH_FOR_APP)  # scpi.c's DMM: prefix
target_link_options(test_meter PRIVATE -fsanitize=address,undefined)
set_target_properties(test_meter PROPERTIES C_STANDARD 11)
add_test(NAME meter COMMAND test_meter)

# The meter's battery test (battest.c)
add_executable(test_battest test_battest.c ../src/battest.c)
target_include_directories(test_battest PRIVATE ../src)
target_compile_options(test_battest PRIVATE ${HOST_FLAGS})
target_link_options(test_battest PRIVATE -fsanitize=address,undefined)
set_target_properties(test_battest PROPERTIES C_STANDARD 11)
add_test(NAME battest COMMAND test_battest)

# The meter's 4-20 mA loop (meterloop.c) against OpenOSC's documented examples
add_executable(test_meterloop test_meterloop.c ../src/meterloop.c ../src/meterfmt.c)
target_include_directories(test_meterloop PRIVATE ../src)
target_compile_options(test_meterloop PRIVATE ${HOST_FLAGS})
target_link_options(test_meterloop PRIVATE -fsanitize=address,undefined)
set_target_properties(test_meterloop PROPERTIES C_STANDARD 11)
add_test(NAME meterloop COMMAND test_meterloop)

# The current clamp (meterclamp.c)
add_executable(test_meterclamp test_meterclamp.c ../src/meterclamp.c ../src/meterfmt.c)
target_include_directories(test_meterclamp PRIVATE ../src)
target_compile_options(test_meterclamp PRIVATE ${HOST_FLAGS})
target_link_options(test_meterclamp PRIVATE -fsanitize=address,undefined)
set_target_properties(test_meterclamp PROPERTIES C_STANDARD 11)
add_test(NAME meterclamp COMMAND test_meterclamp)

# The limit alarm (meteralarm.c): limits, hysteresis, beep times
add_executable(test_meteralarm test_meteralarm.c ../src/meteralarm.c)
target_include_directories(test_meteralarm PRIVATE ../src)
target_compile_options(test_meteralarm PRIVATE ${HOST_FLAGS})
target_link_options(test_meteralarm PRIVATE -fsanitize=address,undefined)
set_target_properties(test_meteralarm PROPERTIES C_STANDARD 11)
add_test(NAME meteralarm COMMAND test_meteralarm)

# gen_scpi.c (OpenOSC's SOURce and OUTPut) against a fake gen.c in the test
add_executable(test_gen_scpi test_gen_scpi.c ../src/gen_scpi.c ../src/genuser.c ../src/scpi_chan.c ../src/scpi.c
  ../src/oscfmt.c)
target_include_directories(test_gen_scpi PRIVATE ../src)
target_compile_options(test_gen_scpi PRIVATE -Wall -Wextra -Werror -fsanitize=address,undefined)
target_link_options(test_gen_scpi PRIVATE -fsanitize=address,undefined)
set_target_properties(test_gen_scpi PROPERTIES C_STANDARD 11)
add_test(NAME gen_scpi COMMAND test_gen_scpi)

add_executable(test_led test_led.c ../src/led.c)
target_include_directories(test_led PRIVATE ../src)
target_compile_options(test_led PRIVATE -Wall -Wextra -Werror -fsanitize=address,undefined)
target_link_options(test_led PRIVATE -fsanitize=address,undefined)
set_target_properties(test_led PROPERTIES C_STANDARD 11)
add_test(NAME led COMMAND test_led)

# beep.c on a fake buzzer register
add_executable(test_beep test_beep.c ../src/beep.c)
target_include_directories(test_beep PRIVATE ../src)
target_compile_options(test_beep PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h")
target_link_options(test_beep PRIVATE -fsanitize=address,undefined)
set_target_properties(test_beep PROPERTIES C_STANDARD 11)
add_test(NAME beep COMMAND test_beep)

# Serial decoders (src/decode/), decode_scpi.c on a fake deep read
set(DECODE_SOURCES ../src/decode/decode.c ../src/decode/uart.c ../src/decode/i2c.c ../src/decode/spi.c ../src/decode/lin.c ../src/decode/can.c ../src/decode/modbus.c ../src/decode/onewire.c ../src/decode/mdio.c ../src/decode/ir.c ../src/decode/ws2812.c)
add_executable(test_decode test_decode.c ${DECODE_SOURCES})
add_executable(test_decode_scpi test_decode_scpi.c ../src/decode_scpi.c ../src/decode_csv.c ../src/scpi.c ${DECODE_SOURCES})
add_executable(test_decode_csv test_decode_csv.c ../src/decode_csv.c ../src/scpi.c)
foreach(t decode decode_scpi decode_csv)
  target_include_directories(test_${t} PRIVATE ../src)
  target_compile_options(test_${t} PRIVATE ${HOST_FLAGS})
  target_link_options(test_${t} PRIVATE -fsanitize=address,undefined)
  set_target_properties(test_${t} PROPERTIES C_STANDARD 11)
  add_test(NAME ${t} COMMAND test_${t})
endforeach()

# The bench's I2C source (bench/i2c-source/): its scripts read back by i2c.c, its times, its commands; and the check that
# its image keeps out of the flash
add_executable(test_i2c_source test_i2c_source.c ../bench/i2c-source/command.c ../bench/i2c-source/pattern.c ${DECODE_SOURCES})
# The source as a program on this machine: commands in, replies and the pattern out, for test_i2cbench.py
add_executable(i2c_source_host i2c_source_host.c ../bench/i2c-source/command.c ../bench/i2c-source/pattern.c)
foreach(t test_i2c_source i2c_source_host)
  target_include_directories(${t} PRIVATE ../src)
  target_compile_options(${t} PRIVATE ${HOST_FLAGS})
  target_link_options(${t} PRIVATE -fsanitize=address,undefined)
  set_target_properties(${t} PROPERTIES C_STANDARD 11)
endforeach()
add_test(NAME i2c_source COMMAND test_i2c_source)
add_test(NAME i2c_source_ram COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_i2c_source_ram.py)

# Random records into every decoder: 20,000 in every run, 230,000 others (as the review's of 2026-12-10) under "full". Seeds
# are fixed; a failure prints its seed and record. float-cast-overflow: "undefined" leaves it out
add_executable(test_decode_fuzz test_decode_fuzz.c ${DECODE_SOURCES})
target_include_directories(test_decode_fuzz PRIVATE ../src)
target_compile_options(test_decode_fuzz PRIVATE ${HOST_FLAGS} -fsanitize=float-cast-overflow)
target_link_options(test_decode_fuzz PRIVATE -fsanitize=address,undefined)
set_target_properties(test_decode_fuzz PROPERTIES C_STANDARD 11)
add_test(NAME decode_fuzz COMMAND test_decode_fuzz 20000 1)
add_test(NAME decode_fuzz_full COMMAND test_decode_fuzz 230000 2)

# Calibration formulas against this unit's record from the flash dump (out/firmware, git-ignored; skipped without it)
set(FLASH_DUMP ${CMAKE_CURRENT_SOURCE_DIR}/../out/firmware/gd32f303-flash-a.bin
  CACHE FILEPATH "MCU flash dump holding the calibration record at 0x7D800")
add_executable(test_cal test_cal.c ../src/cal.c ../src/boardmap.c)
target_include_directories(test_cal PRIVATE ../src)
target_compile_options(test_cal PRIVATE ${HOST_FLAGS})
target_compile_definitions(test_cal PRIVATE FLASH_DUMP="${FLASH_DUMP}")
target_link_options(test_cal PRIVATE -fsanitize=address,undefined)
set_target_properties(test_cal PROPERTIES C_STANDARD 11)
add_test(NAME cal COMMAND test_cal)
set_tests_properties(cal PROPERTIES SKIP_RETURN_CODE 77)

# V/div between the steps
add_executable(test_vdiv test_vdiv.c ../src/vdiv.c)
target_include_directories(test_vdiv PRIVATE ../src)
target_compile_options(test_vdiv PRIVATE ${HOST_FLAGS})
target_link_options(test_vdiv PRIVATE -fsanitize=address,undefined)
set_target_properties(test_vdiv PROPERTIES C_STANDARD 11)
add_test(NAME vdiv COMMAND test_vdiv)

# Timebase list and windows against stock's sweep; the trigger-delay part needs the record, as test_cal
add_executable(test_timebase test_timebase.c stock_fmt.c ../src/timebase.c ../src/vdiv.c ../src/oscfmt.c ../src/scpi.c ../src/cal.c ../src/boardmap.c
  ../src/ui/menu_scope.c ../src/genwave.c ../src/meterloop.c ../src/meterclamp.c ../src/meteralarm.c ../src/meterfmt.c)
target_include_directories(test_timebase PRIVATE ../src)
target_compile_options(test_timebase PRIVATE ${HOST_FLAGS})
target_compile_definitions(test_timebase PRIVATE FLASH_DUMP="${FLASH_DUMP}")
target_link_options(test_timebase PRIVATE -fsanitize=address,undefined)
set_target_properties(test_timebase PROPERTIES C_STANDARD 11)
add_test(NAME timebase COMMAND test_timebase)

# The UI toolkit (src/ui/): drawing, fonts, widgets, menus; also under test_gw_display
set(UI_SOURCES ../src/ui/gfx.c ../src/ui/fonts.c ../src/ui/fonts_text.c ../src/ui/widgets.c ../src/ui/menu.c ../src/ui/menu_scope.c
  ../src/ui/table.c ../src/ui/scope_screen.c ../src/ui/meter_screen.c ../src/ui/gen_screen.c ../src/ui/loader_screen.c ../src/genwave.c
  ../src/meterloop.c ../src/meterclamp.c ../src/meteralarm.c ../src/meterfmt.c)  # meterloop.c: the loop page's names

# meter_ui.c, included by the test, over the real toolkit and beep.c with a fake meter
add_executable(test_meter_ui test_meter_ui.c ../src/beep.c ../src/battest.c ${UI_SOURCES})
target_include_directories(test_meter_ui PRIVATE ../src)
target_compile_options(test_meter_ui PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h")
target_link_options(test_meter_ui PRIVATE -fsanitize=address,undefined)
set_target_properties(test_meter_ui PROPERTIES C_STANDARD 11)
add_test(NAME meter_ui COMMAND test_meter_ui)

# deepread.c through scope.c and the stock backend on a fake FPGA; the backend's choice by the ID registers
set(SCOPE_SOURCES ../src/scope.c ../src/scope_hw.c ../src/scope_hw_fh.c ../src/topbase.c ../src/sinc.c ../src/scope_hw_stock.c ../src/cal.c ../src/boardmap.c ../src/timebase.c ../src/vdiv.c ../src/screenfreq.c
  ../src/ilv.c ../src/ctrfilter.c)
add_executable(test_deepread test_deepread.c ../src/deepread.c fake_link.c ../src/wav_calc.c ${SCOPE_SOURCES})
add_executable(test_scope_hw test_scope_hw.c ../src/deepread.c fake_link.c ../src/wav_calc.c ${SCOPE_SOURCES})
foreach(t deepread scope_hw)
  target_include_directories(test_${t} PRIVATE ../src)
  target_compile_options(test_${t} PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
  target_link_options(test_${t} PRIVATE -fsanitize=address,undefined)
  set_target_properties(test_${t} PROPERTIES C_STANDARD 11)
  add_test(NAME ${t} COMMAND test_${t})
endforeach()

# WAV:VIEW?'s window from the drawn columns: zoyi_scpi.c over scope.c and stock's backend, a fake FPGA drawing a picture
add_executable(test_view test_view.c ../src/deepread.c fake_link.c ../src/zoyi_scpi.c ../src/wav_calc.c ../src/scpi.c ../src/oscfmt.c
  ${SCOPE_SOURCES})
target_include_directories(test_view PRIVATE ../src)
target_compile_definitions(test_view PRIVATE FLASH_FOR_APP)  # scpi.c's set hook, as the main image builds it
target_compile_options(test_view PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
  "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
target_link_options(test_view PRIVATE -fsanitize=address,undefined)
set_target_properties(test_view PROPERTIES C_STANDARD 11)
add_test(NAME view COMMAND test_view)

# Our gateware's core under the firmware's fpga_read and fpga_write: the Verilator model of gw_model.cmake, which says
# why it can't be built (no Verilator 5, no matching C++ compiler); the tests are then reported Skipped.
# test_gw_scope: scope.c and scope_hw_fh.c through scope.h on it (docs/gateware-firmware.md step 3).
# test_gw_fast: captures that follow by themselves, a frame's drawn as one picture; with an image that can't too.
# test_gw_zoom: a stopped record zoomed and moved (a Trig point set too), every format and roll; a fine timebase.
# test_gw_curve: the sin(x)/x curve against the filter, its readings and its setting; an image without it too.
# test_gw_fpga_bench: the bench commands of fpga_bench.c through scpi.c (docs/gateware-bench.md stages 2 and 4).
# test_gw_display: the scope screen over the traces on the panel, roll after the ring's end, gen.c's group (step 4).
# test_gw_meas: measurements, counters, Auto Setup, 64K records and high resolution (step 5).
# test_gw_scpi: zoyi_scpi.c's ACQ:MDEP and record queries on it (step 5).
# test_gw_refs: the reference waveforms in the gateware's two slots and the MCU's frame.
# test_gw_trig: the trigger kinds, holdoff and their counts at each timebase.
# test_gw_fault: gwfault.c's recovery from a lost PLL lock, a reset and a shut lock, and its bounds.
# test_gw_selfcal: both steps of self calibration with trims of our gateware's own, and every setting back.
# test_gw_serial: the UART trigger on frames into the ADC, checked against the decoder's reading of the record.
# test_gw_i2c: the I2C trigger on a bus into the ADC, the byte found against the decoder's.
# test_gw_hires: high resolution's CIC2 filter: levels, edges, false signals and noise against Sample mode and the mean.
# test_gw_gen: gen.c's tables fill every entry; the triangle after a pulse has no sample out of step; the timed pulse.
# Each runs on the design as built (gw_model) or, where it waits for frames and milliseconds more than it measures them,
# on the quick model (gw_model.h); a part named in both lists on both, the second as <name>_quick.
include(${CMAKE_CURRENT_SOURCE_DIR}/gw_model.cmake)
# The host test <target> from <main>, linked with <model>; the sources beside the scope's follow
function(gw_executable target model main)
  add_executable(${target} ${main} ${SCOPE_SOURCES} ../src/deepread.c fake_link.c ../src/wav_calc.c ${ARGN})
  target_include_directories(${target} PRIVATE ../src)
  target_compile_options(${target} PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
  target_compile_definitions(${target} PRIVATE GW_BUILD_ID=${GW_BUILD_ID}U)
  target_link_libraries(${target} PRIVATE ${model})
  target_link_options(${target} PRIVATE -fsanitize=address,undefined)
  set_target_properties(${target} PROPERTIES C_STANDARD 11)
endfunction()

set(gw_sources_gw_fpga_bench ../src/fpga_bench.c ../src/fpga_bench_scpi.c ../src/scpi.c)
set(gw_sources_gw_display ../src/frame.c ../src/gen.c ../src/genuser.c ../src/model.c ${UI_SOURCES})
set(gw_sources_gw_zoom ../src/oscfmt.c ../src/scpi.c)
set(gw_sources_gw_meas ../src/autoset.c ../src/scope_keys.c ../src/oscfmt.c ../src/scpi.c ${UI_SOURCES})
set(gw_sources_gw_scpi ../src/zoyi_scpi.c ../src/osc_scpi.c ../src/scpi.c ../src/oscfmt.c)
set(gw_sources_gw_fault ../src/gwfault.c ../src/gwfault_hw.c ../src/fpga_bench.c ../src/trigout.c ../src/gen.c ../src/genuser.c
  ../src/genwave.c ../src/model.c ../src/scpi.c)
set(gw_sources_gw_selfcal ../src/selfcal.c ../src/selfcal_hw.c ../src/trigout.c ../src/gen.c ../src/genuser.c
  ../src/genwave.c ../src/model.c)
set(gw_sources_gw_trgout ../src/trigout.c ../src/gen.c ../src/genuser.c ../src/genwave.c ../src/model.c ../src/gen_scpi.c
  ../src/zoyi_scpi.c ../src/osc_scpi.c ../src/scpi.c ../src/oscfmt.c)
set(gw_sources_gw_serial ../src/sertrig.c ../src/decode_scpi.c ../src/decode_csv.c ../src/zoyi_scpi.c ../src/osc_scpi.c ../src/scpi.c ../src/oscfmt.c ${DECODE_SOURCES})
set(gw_sources_gw_i2c ${gw_sources_gw_serial} ../src/autoset.c ../src/scope_keys.c ${UI_SOURCES})
set(gw_sources_gw_gen ../src/gen.c ../src/genuser.c ../src/genwave.c ../src/model.c)
set(gw_sources_gw_refs ../src/refs_app.c ../src/frame.c ../src/scope_keys.c ../src/oscfmt.c ../src/scpi.c ${UI_SOURCES})
# The long ones in parts that run side by side, each a run of its own: every function the test's table names, a+b two in
# one run, "older" first an image without FEATURES' REPEAT (each capture started by the MCU). "all": the whole program
set(gw_parts_gw_harness all)
set(gw_parts_gw_fpga_bench all)
set(gw_parts_gw_trig all)
set(gw_parts_gw_scpi trigger_words+mdep+view_axis data_running read_while_stopping+lease_no_record)
set(gw_parts_gw_fast glitch stops rate)
set(gw_parts_gw_meas deep fine_rate mid_capture reads_mid_capture roll_long)
set(gw_parts_gw_scope captures roll peak_two ch2_source delayed fine_step other_version older+captures)
set(gw_quick_gw_display all)
set(gw_quick_gw_refs all)
set(gw_quick_gw_curve exact formats readings setting thin without)
set(gw_quick_gw_fault all)
set(gw_quick_gw_selfcal image zero waits refused)
set(gw_quick_gw_fast glitch kept kept_edges spacing persist persist_moves persist_settings older_glitch place stop_waits stop_place slow slow_persist)
set(gw_quick_gw_avg run+older single stops changes auto edges timebases)
set(gw_quick_gw_trgout terminal gen_out source+older bench)
set(gw_quick_gw_serial data errors automatic interleaved refused words)
set(gw_quick_gw_hires levels edges tones noise limits without)
set(gw_quick_gw_i2c events patterns lines settings idle refused words)
set(gw_quick_gw_gen tables triangle timed)
set(gw_quick_gw_seg single ring reads shown+older modes)
set(gw_quick_gw_scpi interleave mdep_told after_change view_window view_curve fine_vdiv steady_origin points_long between_channels)
set(gw_quick_gw_zoom zoom tref move clipped formats roll sweep fine fine_vdiv none_yet)
set(gw_quick_gw_meas counters readings amplitudes auto_open auto_sine whole_running whole_single hires hires_small hires_live)
# readout alone, at 5 ms/div, is by hand: a second of model time for the path older+readout takes at 1 ms/div
set(gw_quick_gw_scope front_end unseen older+readout boot_500mv older+unseen)
set(GW_TESTS "")
foreach(t gw_harness gw_scope gw_fast gw_zoom gw_curve gw_fpga_bench gw_display gw_meas gw_scpi gw_refs gw_trig gw_fault gw_selfcal gw_avg gw_seg gw_trgout gw_serial gw_i2c gw_hires gw_gen)
  if(NOT TARGET gw_model)
    add_test(NAME ${t} COMMAND ${CMAKE_COMMAND} -E echo "${t} skipped: ${GW_MODEL_SKIP}")
    set_tests_properties(${t} PROPERTIES SKIP_REGULAR_EXPRESSION "skipped")
    continue()
  endif()
  foreach(kind parts quick)
    if(NOT gw_${kind}_${t})
      continue()
    endif()
    set(gw_exe test_${t})
    set(gw_lib gw_model)
    if("${kind}" STREQUAL "quick")
      set(gw_exe test_${t}_quick)
      set(gw_lib gw_model_quick)
    endif()
    gw_executable(${gw_exe} ${gw_lib} test_${t}.c ${gw_sources_${t}})
    if(t STREQUAL gw_scpi OR t STREQUAL gw_trgout OR t STREQUAL gw_serial OR t STREQUAL gw_i2c)
      target_compile_definitions(${gw_exe} PRIVATE FLASH_FOR_APP)  # scpi.c's set hook, as the main image builds it
    endif()
    foreach(p ${gw_${kind}_${t}})
      set(gw_name ${t})
      set(gw_args "")
      if(NOT p STREQUAL all)
        string(REPLACE "+" "_" gw_name ${t}_${p})
        string(REPLACE "+" ";" gw_args ${p})
      endif()
      if(TEST ${gw_name})
        string(APPEND gw_name _quick)
      endif()
      add_test(NAME ${gw_name} COMMAND ${gw_exe} ${gw_args})
      list(APPEND GW_TESTS ${gw_name})
    endforeach()
  endforeach()
endforeach()
# test_gw_groups_<mask>: a bench build's BENCH_GROUPS (gateware-bench.md stages 3-5): only those groups opened
foreach(g 0x00 0x02 0x06 0x0E 0x1E)
  set(t gw_groups_${g})
  if(TARGET gw_model)
    gw_executable(test_${t} gw_model_quick test_gw_groups.c ../src/gen.c ../src/genuser.c ../src/model.c ../src/genwave.c)
    target_compile_definitions(test_${t} PRIVATE BENCH_GROUPS=${g})
    add_test(NAME ${t} COMMAND test_${t})
    list(APPEND GW_TESTS ${t})
  else()
    add_test(NAME ${t} COMMAND ${CMAKE_COMMAND} -E echo "${t} skipped: ${GW_MODEL_SKIP}")
    set_tests_properties(${t} PROPERTIES SKIP_REGULAR_EXPRESSION "skipped")
  endif()
endforeach()

# scope.c's trigger coupling on a fake FPGA, board and log (zeroed record: its fallbacks)
add_executable(test_scope_trig test_scope_trig.c ../src/scope.c ../src/scope_hw.c ../src/scope_hw_fh.c ../src/topbase.c ../src/sinc.c ../src/scope_hw_stock.c ../src/cal.c ../src/boardmap.c ../src/timebase.c ../src/vdiv.c ../src/screenfreq.c ../src/ilv.c ../src/ctrfilter.c)
target_include_directories(test_scope_trig PRIVATE ../src)
target_compile_options(test_scope_trig PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
  "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
target_link_options(test_scope_trig PRIVATE -fsanitize=address,undefined)
set_target_properties(test_scope_trig PROPERTIES C_STANDARD 11)
add_test(NAME scope_trig COMMAND test_scope_trig)

# scope.c's horizontal position: 15/17 running, the time over timebase changes, roll, the stopped pan
add_executable(test_scope_hoff test_scope_hoff.c ../src/scope.c ../src/scope_hw.c ../src/scope_hw_fh.c ../src/topbase.c ../src/sinc.c ../src/scope_hw_stock.c ../src/cal.c ../src/boardmap.c ../src/timebase.c ../src/vdiv.c ../src/screenfreq.c ../src/ilv.c ../src/ctrfilter.c)
target_include_directories(test_scope_hoff PRIVATE ../src)
target_compile_options(test_scope_hoff PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
  "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
target_link_options(test_scope_hoff PRIVATE -fsanitize=address,undefined)
set_target_properties(test_scope_hoff PROPERTIES C_STANDARD 11)
add_test(NAME scope_hoff COMMAND test_scope_hoff)

# scope.c's V/div ladder, attenuator relay pulse and trigger levels against stock's emulated steps (vdiv_cases.h) with
# this unit's record from the flash dump (skipped without it); one process per scenario, scope.c keeps its state
add_executable(test_scope_vdiv test_scope_vdiv.c stock_fmt.c ../src/scope.c ../src/scope_hw.c ../src/scope_hw_fh.c ../src/topbase.c ../src/sinc.c ../src/scope_hw_stock.c ../src/cal.c ../src/boardmap.c ../src/timebase.c ../src/vdiv.c ../src/screenfreq.c
  ../src/oscfmt.c ../src/scpi.c ../src/ilv.c ../src/ctrfilter.c)
target_include_directories(test_scope_vdiv PRIVATE ../src)
target_compile_options(test_scope_vdiv PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
  "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
target_compile_definitions(test_scope_vdiv PRIVATE FLASH_DUMP="${FLASH_DUMP}")
target_link_options(test_scope_vdiv PRIVATE -fsanitize=address,undefined)
set_target_properties(test_scope_vdiv PROPERTIES C_STANDARD 11)
foreach(i 0 1 2 3 4 5 levels)
  add_test(NAME scope_vdiv_${i} COMMAND test_scope_vdiv ${i})
  set_tests_properties(scope_vdiv_${i} PROPERTIES SKIP_RETURN_CODE 77)
endforeach()

# The trigger level in the settings record: every level round-trips at every probe and range, old records load
add_executable(test_settings_level test_settings_level.c ../src/settings_level.c ../src/scope.c ../src/scope_hw.c ../src/scope_hw_fh.c ../src/topbase.c ../src/sinc.c ../src/scope_hw_stock.c ../src/cal.c ../src/boardmap.c
  ../src/timebase.c ../src/vdiv.c ../src/screenfreq.c ../src/ilv.c ../src/ctrfilter.c)
target_include_directories(test_settings_level PRIVATE ../src)
target_compile_options(test_settings_level PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
  "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
target_link_options(test_settings_level PRIVATE -fsanitize=address,undefined)
set_target_properties(test_settings_level PROPERTIES C_STANDARD 11)
add_test(NAME settings_level COMMAND test_settings_level)

# scope.c's screen readout (pairs at one value per column) and the fast timebases' frequency measurements
add_executable(test_scope_screen test_scope_screen.c ../src/scope.c ../src/scope_hw.c ../src/scope_hw_fh.c ../src/topbase.c ../src/sinc.c ../src/scope_hw_stock.c ../src/cal.c ../src/boardmap.c ../src/timebase.c ../src/vdiv.c ../src/screenfreq.c ../src/ilv.c ../src/ctrfilter.c)
target_include_directories(test_scope_screen PRIVATE ../src)
target_compile_options(test_scope_screen PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
  "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
target_link_options(test_scope_screen PRIVATE -fsanitize=address,undefined)
set_target_properties(test_scope_screen PROPERTIES C_STANDARD 11)
add_test(NAME scope_screen COMMAND test_scope_screen)

add_executable(test_battery test_battery.c ../src/battery.c)
target_include_directories(test_battery PRIVATE ../src)
target_compile_options(test_battery PRIVATE ${HOST_FLAGS})
target_compile_definitions(test_battery PRIVATE BATTERY_HOST_TEST)
target_link_options(test_battery PRIVATE -fsanitize=address,undefined)
add_test(NAME battery COMMAND test_battery)
# battery.c on a fake ADC0: the MCU's temperature sensor beside the battery and PC3
add_executable(test_battery_adc test_battery_adc.c)
target_include_directories(test_battery_adc PRIVATE ../src)
target_include_directories(test_battery_adc SYSTEM PRIVATE fake_regs)
target_compile_options(test_battery_adc PRIVATE ${HOST_FLAGS})
target_link_options(test_battery_adc PRIVATE -fsanitize=address,undefined)
set_target_properties(test_battery_adc PROPERTIES C_STANDARD 11)
add_test(NAME battery_adc COMMAND test_battery_adc)

# powermgr.c's backlight (dim, wake, low-battery halving, the blank at power-off) against stubbed lcd, log and line counters
add_executable(test_powermgr test_powermgr.c ../src/powermgr.c ../src/power_scpi.c ../src/scpi.c ../src/battery.c)
target_include_directories(test_powermgr PRIVATE ../src)
target_compile_options(test_powermgr PRIVATE ${HOST_FLAGS})
target_compile_definitions(test_powermgr PRIVATE BATTERY_HOST_TEST)
target_link_options(test_powermgr PRIVATE -fsanitize=address,undefined)
add_test(NAME powermgr COMMAND test_powermgr)

add_executable(test_wake test_wake.c ../src/wake.c)  # System > Wake on: the meter's activity rule
target_include_directories(test_wake PRIVATE ../src)
target_compile_options(test_wake PRIVATE ${HOST_FLAGS})
target_link_options(test_wake PRIVATE -fsanitize=address,undefined)
add_test(NAME wake COMMAND test_wake)

add_executable(test_crc32 test_crc32.c ../src/crc32.c)  # the loader's image check
target_include_directories(test_crc32 PRIVATE ../src)
target_compile_options(test_crc32 PRIVATE ${HOST_FLAGS})
target_link_options(test_crc32 PRIVATE -fsanitize=address,undefined)
add_test(NAME crc32 COMMAND test_crc32)

# SCPI over USART0: the line ring, replies through the TX ring, base64 for binary ones, LOG?, on a fake UART
add_executable(test_uart_scpi test_uart_scpi.c ../src/uart_scpi.c ../src/reply_rd.c ../src/line_rx.c ../src/log.c ../src/scpi.c ../src/uart_baud.c ../src/uart_flow.c)
target_include_directories(test_uart_scpi PRIVATE ../src)
target_compile_options(test_uart_scpi PRIVATE ${HOST_FLAGS})
target_link_options(test_uart_scpi PRIVATE -fsanitize=address,undefined)
set_target_properties(test_uart_scpi PROPERTIES C_STANDARD 11)
add_test(NAME uart_scpi COMMAND test_uart_scpi)

# The reply reader both links share (usb_comp.c, uart_scpi.c): segments, a streamed binary part, refills, a drop
add_executable(test_reply_rd test_reply_rd.c ../src/reply_rd.c)
target_include_directories(test_reply_rd PRIVATE ../src)
target_compile_options(test_reply_rd PRIVATE ${HOST_FLAGS})
target_link_options(test_reply_rd PRIVATE -fsanitize=address,undefined)
set_target_properties(test_reply_rd PROPERTIES C_STANDARD 11)
add_test(NAME reply_rd COMMAND test_reply_rd)

# The USART0 link rate (the fixed constant's register error, the counters' query) and the DMA receive ring on a fake counter
add_executable(test_uart_baud test_uart_baud.c ../src/uart_baud.c ../src/scpi.c)
add_executable(test_uart_rx test_uart_rx.c ../src/uart_rx.c ../src/line_rx.c)
add_executable(test_uart_flow test_uart_flow.c ../src/uart_flow.c)
foreach(t uart_baud uart_rx uart_flow)
  target_include_directories(test_${t} PRIVATE ../src)
  target_compile_options(test_${t} PRIVATE ${HOST_FLAGS})
  target_link_options(test_${t} PRIVATE -fsanitize=address,undefined)
  set_target_properties(test_${t} PROPERTIES C_STANDARD 11)
  add_test(NAME ${t} COMMAND test_${t})
endforeach()

add_executable(test_update test_update.c ../src/loader/update.c ../src/boardmap.c ../src/line_rx.c ../src/scpi.c ../src/crc32.c)  # fake flash
target_include_directories(test_update PRIVATE ../src ../src/loader)
target_compile_options(test_update PRIVATE ${HOST_FLAGS})
target_link_options(test_update PRIVATE -fsanitize=address,undefined)
set_target_properties(test_update PROPERTIES C_STANDARD 11)
add_test(NAME update COMMAND test_update)

add_executable(test_settings_log test_settings_log.c ../src/settings_log.c ../src/crc32.c)  # on a fake flash
target_include_directories(test_settings_log PRIVATE ../src)
target_compile_options(test_settings_log PRIVATE ${HOST_FLAGS})
target_link_options(test_settings_log PRIVATE -fsanitize=address,undefined)
set_target_properties(test_settings_log PROPERTIES C_STANDARD 11)
add_test(NAME settings_log COMMAND test_settings_log)

# The data flash: driver and write policy on a fake GD25Q64E (fake_dataflash.h: page and sector rules, busy time, power
# cuts that tear the op in progress) and the settings ring over it. The "full" run adds the scatter tear model with more seeds.
add_executable(test_dataflash test_dataflash.c ../src/dataflash.c ../src/dataflash_policy.c ../src/settings_log.c ../src/crc32.c)
add_executable(test_dataflash_store test_dataflash_store.c ../src/dataflash.c ../src/dataflash_policy.c ../src/settings_log.c
  ../src/crc32.c)
add_executable(test_dflash_etest test_dflash_etest.c ../src/dflash_etest.c ../src/dataflash.c ../src/dataflash_policy.c
  ../src/settings_log.c ../src/crc32.c)
add_executable(test_dflash_report test_dflash_report.c ../src/dflash_report.c ../src/dataflash.c ../src/dataflash_policy.c
  ../src/settings_log.c ../src/crc32.c)
add_executable(test_shots test_shots.c ../src/clock.c ../src/shots.c ../src/shots_scpi.c ../src/scrpng.c ../src/png_enc.c ../src/scpi.c ../src/dataflash.c ../src/dataflash_policy.c
  ../src/settings_log.c ../src/crc32.c)
add_executable(test_refs test_refs.c ../src/refs.c ../src/dataflash.c ../src/dataflash_policy.c ../src/settings_log.c ../src/crc32.c)
add_executable(test_mlog test_mlog.c ../src/mlog.c ../src/dataflash.c ../src/dataflash_policy.c ../src/settings_log.c ../src/crc32.c ../src/clock.c)
add_executable(test_dlog test_dlog.c ../src/dlog.c ../src/dataflash.c ../src/dataflash_policy.c ../src/settings_log.c ../src/crc32.c ../src/clock.c)
add_executable(test_waves test_waves.c ../src/waves.c ../src/dataflash.c ../src/dataflash_policy.c ../src/settings_log.c ../src/crc32.c)
add_executable(test_logs_app test_logs_app.c ../src/logs_app.c ../src/meterclamp.c ../src/meterfmt.c ../src/waves.c ../src/mlog.c ../src/dataflash.c
  ../src/dataflash_policy.c ../src/settings_log.c ../src/crc32.c ../src/clock.c)
add_executable(test_clock test_clock.c ../src/clock.c)
set(GATEWARE_SOURCES ../src/fpgaflash.c ../src/gateware_scpi.c ../src/gwinstall.c ../src/gwstore.c ../src/stockfat.c ../src/gwauto.c ../src/dataflash.c
  ../src/dataflash_policy.c ../src/settings_log.c ../src/scpi.c ../src/crc32.c)
add_executable(test_gateware_server gateware_server.c ${GATEWARE_SOURCES})
add_executable(test_fpgaflash test_fpgaflash.c ${GATEWARE_SOURCES})
add_executable(test_gwinstall test_gwinstall.c ${GATEWARE_SOURCES})
add_executable(test_logcsv test_logcsv.c ../src/logcsv.c ../src/clock.c)
foreach(t dataflash dataflash_store dflash_etest dflash_report shots refs mlog dlog waves logcsv logs_app clock fpgaflash gwinstall gateware_server)
  target_include_directories(test_${t} PRIVATE ../src)
  target_compile_options(test_${t} PRIVATE ${HOST_FLAGS})
  target_link_options(test_${t} PRIVATE -fsanitize=address,undefined)
  set_target_properties(test_${t} PROPERTIES C_STANDARD 11)
endforeach()
add_test(NAME dataflash COMMAND test_dataflash)
add_test(NAME dataflash_store COMMAND test_dataflash_store)
add_test(NAME dataflash_store_full COMMAND test_dataflash_store full)
add_test(NAME dflash_etest COMMAND test_dflash_etest)
add_test(NAME dflash_report COMMAND test_dflash_report)
add_test(NAME shots COMMAND test_shots)
add_test(NAME refs COMMAND test_refs)
add_test(NAME mlog COMMAND test_mlog)
add_test(NAME dlog COMMAND test_dlog)
# tools/host/declog.py reads a log the C side wrote
add_test(NAME dlog_dump COMMAND ${CMAKE_COMMAND} -E env DLOG_DUMP=${CMAKE_CURRENT_BINARY_DIR}/dlog.bin $<TARGET_FILE:test_dlog>)
set_tests_properties(dlog_dump PROPERTIES FIXTURES_SETUP dlogdump)
add_test(NAME declog_py COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_declog.py ${CMAKE_CURRENT_BINARY_DIR}/dlog.bin)
set_tests_properties(declog_py PROPERTIES FIXTURES_REQUIRED dlogdump)
add_test(NAME waves COMMAND test_waves)
add_test(NAME logs_app COMMAND test_logs_app)
add_test(NAME clock COMMAND test_clock)
add_test(NAME fpgaflash COMMAND test_fpgaflash)
add_test(NAME fpgaflash_full COMMAND test_fpgaflash full)
add_test(NAME gwinstall COMMAND test_gwinstall)
foreach(p store install auto)  # its power cuts at many more steps
  add_test(NAME gwinstall_full_${p} COMMAND test_gwinstall ${p})
endforeach()
add_test(NAME logcsv COMMAND test_logcsv)

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# The PNG encoder (src/png_enc.c): test_png_enc writes images, test_png_enc.py reads them back with zlib (CRCs, Adler-32, pixels)
add_executable(test_png_enc test_png_enc.c ../src/png_enc.c ../src/crc32.c)
target_include_directories(test_png_enc PRIVATE ../src)
target_compile_options(test_png_enc PRIVATE ${HOST_FLAGS})
target_link_options(test_png_enc PRIVATE -fsanitize=address,undefined)
set_target_properties(test_png_enc PROPERTIES C_STANDARD 11)
add_test(NAME png_enc COMMAND test_png_enc ${CMAKE_CURRENT_BINARY_DIR}/png-out)
add_test(NAME png_enc_read COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_png_enc.py ${CMAKE_CURRENT_BINARY_DIR}/png-out)
set_tests_properties(png_enc PROPERTIES FIXTURES_SETUP png_images)
set_tests_properties(png_enc_read PROPERTIES FIXTURES_REQUIRED png_images)

# The loader slots: stage 0's choice, the main image's slot writer with a power cut at every step, the flash ranges
foreach(t slots boardmap loader_update flash_policy model)
  set(extra "")
  if(t STREQUAL slots)
    set(extra ../src/slots.c ../src/boardmap.c ../src/crc32.c)
  elseif(t STREQUAL model)  # the model string of the unit's record
    set(extra ../src/model.c)
  elseif(t STREQUAL loader_update)
    set(extra ../src/loader_update.c ../src/slots.c ../src/crc32.c ../src/flash_policy.c ../src/boardmap.c)
  elseif(t STREQUAL boardmap)  # the board told by stage 0's place
    set(extra ../src/boardmap.c ../src/slots.c ../src/crc32.c)
  else()
    set(extra ../src/flash_policy.c ../src/boardmap.c ../src/slots.c ../src/crc32.c)
  endif()
  add_executable(test_${t} test_${t}.c ${extra})
  target_include_directories(test_${t} PRIVATE ../src)
  target_compile_options(test_${t} PRIVATE ${HOST_FLAGS})
  target_link_options(test_${t} PRIVATE -fsanitize=address,undefined)
  set_target_properties(test_${t} PROPERTIES C_STANDARD 11)
  add_test(NAME ${t} COMMAND test_${t})
endforeach()

# loader_mgr.c: the main image's slot update policy, on a fake flash and the real mkslots.py's blobs
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/fake_blobs.c ${CMAKE_CURRENT_BINARY_DIR}/fake_b.bin
  COMMAND ${CMAKE_COMMAND} -E env FREEHDS_BOARD=${FREEHDS_BOARD} ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/make_fake_blobs.py ${CMAKE_CURRENT_BINARY_DIR}/fake_blobs.c
    ${CMAKE_CURRENT_BINARY_DIR}/fake_b.bin
  DEPENDS make_fake_blobs.py ../tools/mkslots.py ../tools/oslayout.py ../src/layout.h)
add_custom_target(fake_blobs_gen DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/fake_blobs.c ${CMAKE_CURRENT_BINARY_DIR}/fake_b.bin)
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/fake_blobs.c PROPERTIES GENERATED TRUE)
add_executable(test_loader_mgr test_loader_mgr.c ../src/loader_mgr.c ../src/loader_update.c ../src/slots.c
  ../src/flash_policy.c ../src/boardmap.c ../src/crc32.c ../src/scpi.c ${CMAKE_CURRENT_BINARY_DIR}/fake_blobs.c)
target_include_directories(test_loader_mgr PRIVATE ../src)
target_compile_definitions(test_loader_mgr PRIVATE FAKE_B_BIN="${CMAKE_CURRENT_BINARY_DIR}/fake_b.bin")
target_compile_options(test_loader_mgr PRIVATE ${HOST_FLAGS})
target_link_options(test_loader_mgr PRIVATE -fsanitize=address,undefined)
set_target_properties(test_loader_mgr PROPERTIES C_STANDARD 11)
add_dependencies(test_loader_mgr fake_blobs_gen)
add_test(NAME loader_mgr COMMAND test_loader_mgr)

# stage 0's choice as the 1 MB board's stage 0 is built, and mkinstall.py's image for each board, read back by slots.c
add_executable(test_slots_1m test_slots.c ../src/slots.c ../src/boardmap.c ../src/crc32.c)
add_executable(test_install_image test_install_image.c ../src/slots.c ../src/boardmap.c ../src/crc32.c)
add_executable(test_install_image_1m test_install_image.c ../src/slots.c ../src/boardmap.c ../src/crc32.c)
foreach(t slots_1m install_image install_image_1m)
  target_include_directories(test_${t} PRIVATE ../src)
  target_compile_options(test_${t} PRIVATE ${HOST_FLAGS})
  target_link_options(test_${t} PRIVATE -fsanitize=address,undefined)
  set_target_properties(test_${t} PROPERTIES C_STANDARD 11)
endforeach()
target_compile_definitions(test_slots_1m PRIVATE STAGE0_1M)
target_compile_definitions(test_install_image_1m PRIVATE STAGE0_1M)
add_test(NAME slots_1m COMMAND test_slots_1m)
add_test(NAME mkinstall COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_mkinstall.py)
add_test(NAME install_image_write COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_mkinstall.py
  --write ${CMAKE_CURRENT_BINARY_DIR}/fake_install.bin ${CMAKE_CURRENT_BINARY_DIR}/fake_install_1mb.bin)
add_test(NAME install_image COMMAND test_install_image ${CMAKE_CURRENT_BINARY_DIR}/fake_install.bin)
add_test(NAME install_image_1m COMMAND test_install_image_1m ${CMAKE_CURRENT_BINARY_DIR}/fake_install_1mb.bin)
set_tests_properties(install_image_write PROPERTIES FIXTURES_SETUP fake_install)
set_tests_properties(install_image install_image_1m PROPERTIES FIXTURES_REQUIRED fake_install)

# The layout lives in src/layout.h only: linker scripts, tools/re/mcuflash.py and tools/oscupdate.py are checked
# against it, and the scope's link rate against the bridge's
add_test(NAME layout COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/../tools/check_layout.py)

# The check of constants past the fast flash, which every link of the main image runs, on a small map
add_test(NAME cold_rodata COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_cold_rodata.py)

add_executable(test_layout_c test_layout.c)
target_include_directories(test_layout_c PRIVATE ../src)
target_compile_options(test_layout_c PRIVATE ${HOST_FLAGS})
target_link_options(test_layout_c PRIVATE -fsanitize=address,undefined)
set_target_properties(test_layout_c PROPERTIES C_STANDARD 11)
add_test(NAME layout_relations COMMAND test_layout_c)

# mcuflash.py's check of what write-app may flash (synthetic images, no probe)
add_test(NAME mcuflash COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_mcuflash.py)
add_test(NAME backup COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_backup.py)
# The SWD tools' OpenOCD sessions whole, against fake_openocd.tcl (skips without tclsh)
add_test(NAME swd_guard COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_swd_guard.py)
# gateware/tools/sinc_coef.py's two tables, the gateware's and the firmware's, as it writes them
add_test(NAME sinc_coef COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/../gateware/tools/sinc_coef.py --check)
# gateware/sim/run.py's tool runs with a fake Verilator: a timeout's message and tail, --version checked
add_test(NAME gw_run COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_gw_run.py)
add_test(NAME fabric COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_fabric.py)

# The main image's word-wide memset, built here as os_memset and compared with the host's
add_executable(test_fastmem test_fastmem.c ../src/fastmem.c)
target_compile_definitions(test_fastmem PRIVATE FASTMEM_MEMSET=os_memset)
target_compile_options(test_fastmem PRIVATE ${HOST_FLAGS})
target_link_options(test_fastmem PRIVATE -fsanitize=address,undefined)
set_target_properties(test_fastmem PROPERTIES C_STANDARD 11)
add_test(NAME fastmem COMMAND test_fastmem)

# UI toolkit (src/ui/): drawing, fonts, widgets, menus (UI_SOURCES, above)

# frame.c (the screen in bands) on a fake lcd.c
add_executable(test_frame test_frame.c ../src/frame.c ${UI_SOURCES})
target_include_directories(test_frame PRIVATE ../src)
target_compile_options(test_frame PRIVATE ${HOST_FLAGS})
target_link_options(test_frame PRIVATE -fsanitize=address,undefined)
set_target_properties(test_frame PROPERTIES C_STANDARD 11)
add_test(NAME frame COMMAND test_frame)

add_executable(test_scheme test_scheme.c ../src/scheme.c ${UI_SOURCES})
target_include_directories(test_scheme PRIVATE ../src)
target_compile_options(test_scheme PRIVATE ${HOST_FLAGS})
target_link_options(test_scheme PRIVATE -fsanitize=address,undefined)
set_target_properties(test_scheme PROPERTIES C_STANDARD 11)
add_test(NAME scheme COMMAND test_scheme)
add_executable(test_ui test_ui.c ${UI_SOURCES} ../src/timebase.c ../src/vdiv.c)  # timebase.c: the names F1 shows
target_include_directories(test_ui PRIVATE ../src)
target_compile_options(test_ui PRIVATE ${HOST_FLAGS})
target_link_options(test_ui PRIVATE -fsanitize=address,undefined)
set_target_properties(test_ui PROPERTIES C_STANDARD 11)
add_test(NAME ui COMMAND test_ui)

# The loader's screens with its own flags: the fixed fonts, its text box, every message of src/loader/ (loader_screen.c and
# widgets.c are included by the test); PNGs in build-host/loader-screen/
add_executable(test_loader_screen test_loader_screen.c ../src/ui/gfx.c ../src/ui/fonts.c ../src/png_enc.c ../src/crc32.c)
target_include_directories(test_loader_screen PRIVATE ../src ../src/ui)
target_compile_options(test_loader_screen PRIVATE ${HOST_FLAGS})
target_compile_definitions(test_loader_screen PRIVATE FLASH_FOR_LOADER LOADER_SRC="${CMAKE_CURRENT_SOURCE_DIR}/../src/loader")
target_link_options(test_loader_screen PRIVATE -fsanitize=address,undefined)
set_target_properties(test_loader_screen PROPERTIES C_STANDARD 11)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/loader-screen)
add_test(NAME loader_screen COMMAND test_loader_screen ${CMAKE_CURRENT_BINARY_DIR}/loader-screen)

# The generated font tables' sizes (the test includes fonts.c and fonts_text.c to see their arrays)
add_executable(test_fonts test_fonts.c)
target_include_directories(test_fonts PRIVATE ../src)
target_compile_options(test_fonts PRIVATE ${HOST_FLAGS})
target_link_options(test_fonts PRIVATE -fsanitize=address,undefined)
set_target_properties(test_fonts PROPERTIES C_STANDARD 11)
add_test(NAME fonts COMMAND test_fonts)

# Screen previews to PNG in build-host/ui-preview/ (needs zlib; skipped without it)
find_package(ZLIB)
set(XY_SOURCES ../src/xy.c ../src/fft.c ../src/genwave.c)  # ui_preview draws the X-Y view with them
if(ZLIB_FOUND)
  add_executable(ui_preview ui_preview.c ../src/png_enc.c ../src/crc32.c ${UI_SOURCES} ${XY_SOURCES})
  target_include_directories(ui_preview PRIVATE ../src)
  target_compile_options(ui_preview PRIVATE -Wall -Wextra -Werror)
  target_link_libraries(ui_preview PRIVATE ZLIB::ZLIB)
  set_target_properties(ui_preview PROPERTIES C_STANDARD 11)
  file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/ui-preview)
  add_test(NAME ui_preview COMMAND ui_preview ${CMAKE_CURRENT_BINARY_DIR}/ui-preview)
  set_tests_properties(ui_preview PROPERTIES FIXTURES_SETUP preview_images)
  add_test(NAME ui_preview_png COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_png_enc.py ${CMAKE_CURRENT_BINARY_DIR}/ui-preview "*.fw.png")
  set_tests_properties(ui_preview_png PROPERTIES FIXTURES_REQUIRED preview_images)

  # Every preview screen again in frame.c's bands (ui_bands.c): each band equals those rows of the whole frame
  add_library(ui_preview_bands OBJECT ui_preview.c)
  target_include_directories(ui_preview_bands PRIVATE ../src)
  target_compile_options(ui_preview_bands PRIVATE -Wall -Wextra -Werror)
  target_compile_definitions(ui_preview_bands PRIVATE main=preview_main ui_scope_draw=band_scope
    ui_meter_draw=band_meter ui_gen_draw=band_gen ui_loader_screen=band_loader ui_menu_draw=band_menu)
  set_target_properties(ui_preview_bands PROPERTIES C_STANDARD 11)
  add_executable(test_ui_bands ui_bands.c $<TARGET_OBJECTS:ui_preview_bands> ${XY_SOURCES} ../src/png_enc.c ../src/crc32.c
    ${UI_SOURCES})
  target_include_directories(test_ui_bands PRIVATE ../src)
  target_compile_options(test_ui_bands PRIVATE ${HOST_FLAGS})
  target_link_options(test_ui_bands PRIVATE -fsanitize=address,undefined)
  target_link_libraries(test_ui_bands PRIVATE ZLIB::ZLIB)
  set_target_properties(test_ui_bands PROPERTIES C_STANDARD 11)
  file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/ui-bands)
  add_test(NAME ui_bands COMMAND test_ui_bands ${CMAKE_CURRENT_BINARY_DIR}/ui-bands)
endif()

# power_ui.c and gen_ui.c: releasing the power key leaves a number edit on the generator screen open (C7)
add_executable(test_power_ui test_power_ui.c ../src/power_ui.c ../src/gen_ui.c ../src/genuser.c ../src/frame.c ${UI_SOURCES})
target_include_directories(test_power_ui PRIVATE ../src)
target_compile_options(test_power_ui PRIVATE ${HOST_FLAGS})
target_link_options(test_power_ui PRIVATE -fsanitize=address,undefined)
set_target_properties(test_power_ui PROPERTIES C_STANDARD 11)
add_test(NAME power_ui COMMAND test_power_ui)

# scope_keys.c (F1-F3 modes, arrows, holds) on scope.c with a fake FPGA; the UI sources give the names and number formats
add_executable(test_scope_keys test_scope_keys.c ../src/scope_keys.c ../src/scope.c ../src/scope_hw.c ../src/scope_hw_fh.c ../src/topbase.c ../src/sinc.c ../src/scope_hw_stock.c ../src/cal.c ../src/boardmap.c ../src/timebase.c ../src/vdiv.c
  ../src/oscfmt.c ../src/scpi.c ../src/screenfreq.c ../src/ilv.c ../src/ctrfilter.c ${UI_SOURCES})
target_include_directories(test_scope_keys PRIVATE ../src)
target_compile_options(test_scope_keys PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
  "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
target_link_options(test_scope_keys PRIVATE -fsanitize=address,undefined)
set_target_properties(test_scope_keys PROPERTIES C_STANDARD 11)
add_test(NAME scope_keys COMMAND test_scope_keys)

# scope_ui.c on the same scope.c and fake FPGA, its other neighbours stubbed; its ui_scope_draw renamed so the test
# sees each view drawn: Back and the decode table, the cards' timer and boxes, Span Record after a pan, the real
# refs_app.c's slots
add_library(scope_ui_spy OBJECT ../src/scope_ui.c)
add_executable(test_scope_ui test_scope_ui.c $<TARGET_OBJECTS:scope_ui_spy> ../src/scope_keys.c ../src/scope.c
  ../src/trigout.c ../src/refs_app.c ../src/scope_hw.c ../src/scope_hw_fh.c ../src/topbase.c ../src/sinc.c ../src/scope_hw_stock.c ../src/cal.c ../src/boardmap.c ../src/timebase.c ../src/vdiv.c
  ../src/oscfmt.c ../src/scpi.c ../src/screenfreq.c ../src/ilv.c
  ../src/ctrfilter.c ../src/frame.c ${UI_SOURCES})
target_compile_definitions(scope_ui_spy PRIVATE ui_scope_draw=spy_scope_draw)
foreach(t scope_ui_spy test_scope_ui)
  target_include_directories(${t} PRIVATE ../src)
  target_compile_options(${t} PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
  set_target_properties(${t} PROPERTIES C_STANDARD 11)
endforeach()
target_link_options(test_scope_ui PRIVATE -fsanitize=address,undefined)
set_target_properties(test_scope_ui PROPERTIES C_STANDARD 11)
add_test(NAME scope_ui COMMAND test_scope_ui)

# modes.c on scope.c and our backend with a fake ACQ_STATUS, its other neighbours stubbed: a screen change during a
# waiting Stop leaves the scope stopped
add_executable(test_modes test_modes.c ../src/modes.c ../src/deepread.c fake_link.c ../src/wav_calc.c ../src/led.c ${SCOPE_SOURCES})
target_include_directories(test_modes PRIVATE ../src)
target_compile_options(test_modes PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
  "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h"
  "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_modes_env.h")
target_link_options(test_modes PRIVATE -fsanitize=address,undefined)
set_target_properties(test_modes PROPERTIES C_STANDARD 11)
add_test(NAME modes COMMAND test_modes)

# keyev.c: press, hold, repeat, release, injection
add_executable(test_keyev test_keyev.c ../src/keyev.c)
target_include_directories(test_keyev PRIVATE ../src)
target_compile_options(test_keyev PRIVATE ${HOST_FLAGS})
target_link_options(test_keyev PRIVATE -fsanitize=address,undefined)
set_target_properties(test_keyev PROPERTIES C_STANDARD 11)
add_test(NAME keyev COMMAND test_keyev)

# sinc.c: the gateware's filter against the ideal curve, its symmetry and limits
add_executable(test_sinc test_sinc.c ../src/sinc.c)
target_include_directories(test_sinc PRIVATE ../src)
target_compile_options(test_sinc PRIVATE ${HOST_FLAGS})
target_link_options(test_sinc PRIVATE -fsanitize=address,undefined)
set_target_properties(test_sinc PROPERTIES C_STANDARD 11)
add_test(NAME sinc COMMAND test_sinc)

# topbase.c: top and base of synthetic screens
add_executable(test_topbase test_topbase.c ../src/topbase.c)
target_include_directories(test_topbase PRIVATE ../src)
target_compile_options(test_topbase PRIVATE ${HOST_FLAGS})
target_link_options(test_topbase PRIVATE -fsanitize=address,undefined)
set_target_properties(test_topbase PROPERTIES C_STANDARD 11)
add_test(NAME topbase COMMAND test_topbase)

# screenfreq.c: the period of synthetic screens
add_executable(test_screenfreq test_screenfreq.c ../src/screenfreq.c)
target_include_directories(test_screenfreq PRIVATE ../src)
target_compile_options(test_screenfreq PRIVATE ${HOST_FLAGS})
target_link_options(test_screenfreq PRIVATE -fsanitize=address,undefined)
set_target_properties(test_screenfreq PROPERTIES C_STANDARD 11)
add_test(NAME screenfreq COMMAND test_screenfreq)

# autoset.c on scope.c with a fake FPGA reporting a synthetic signal
add_executable(test_autoset test_autoset.c ../src/autoset.c ../src/scope_keys.c ../src/scope.c ../src/scope_hw.c ../src/scope_hw_fh.c ../src/topbase.c ../src/sinc.c ../src/scope_hw_stock.c ../src/cal.c ../src/boardmap.c ../src/timebase.c ../src/vdiv.c
  ../src/oscfmt.c ../src/scpi.c ../src/screenfreq.c ../src/ilv.c ../src/ctrfilter.c ${UI_SOURCES})
target_include_directories(test_autoset PRIVATE ../src)
target_compile_options(test_autoset PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
  "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
target_link_options(test_autoset PRIVATE -fsanitize=address,undefined)
set_target_properties(test_autoset PROPERTIES C_STANDARD 11)
add_test(NAME autoset COMMAND test_autoset)

# ilv.c: which interleave trims are valid
add_executable(test_ilv test_ilv.c ../src/ilv.c ../src/settings_log.c ../src/crc32.c)
target_include_directories(test_ilv PRIVATE ../src)
target_compile_options(test_ilv PRIVATE ${HOST_FLAGS})
target_link_options(test_ilv PRIVATE -fsanitize=address,undefined)
set_target_properties(test_ilv PROPERTIES C_STANDARD 11)
add_test(NAME ilv COMMAND test_ilv)

# busy_wait.h: the wait of a settings save on a running erase (C2: an even start time failed at once)
add_executable(test_busy_wait test_busy_wait.c)
target_include_directories(test_busy_wait PRIVATE ../src)
target_compile_options(test_busy_wait PRIVATE ${HOST_FLAGS})
target_link_options(test_busy_wait PRIVATE -fsanitize=address,undefined)
set_target_properties(test_busy_wait PROPERTIES C_STANDARD 11)
add_test(NAME busy_wait COMMAND test_busy_wait)

# The settings record loaded through settings.c's real block table (settings_record.c): every length an earlier build wrote
add_executable(test_record test_record.c ../src/settings_record.c ../src/vdiv.c ../src/settings_level.c ../src/ilv.c ../src/meterfmt.c ../src/meterloop.c ../src/meterclamp.c ../src/meteralarm.c ../src/battery.c
  ../src/settings_log.c ../src/crc32.c)
target_include_directories(test_record PRIVATE ../src)
target_compile_options(test_record PRIVATE ${HOST_FLAGS})
target_compile_definitions(test_record PRIVATE BATTERY_HOST_TEST)
target_link_options(test_record PRIVATE -fsanitize=address,undefined)
set_target_properties(test_record PROPERTIES C_STANDARD 11)
add_test(NAME record COMMAND test_record)

# settings.c's Acquire block under stock's gateware: a stored Hi-res kept until another mode is picked, then given up;
# Restore defaults through the real decode_scpi.c
add_executable(test_settings_acq test_settings_acq.c ../src/settings.c ../src/decode_scpi.c ../src/decode_csv.c ../src/scpi.c ${DECODE_SOURCES} ${SCOPE_SOURCES} ../src/settings_record.c
  ../src/settings_level.c ../src/settings_log.c ../src/crc32.c ../src/meterfmt.c ../src/meterloop.c ../src/meterclamp.c ../src/meteralarm.c ../src/battery.c ../src/textwin.c)
target_include_directories(test_settings_acq PRIVATE ../src)
target_compile_options(test_settings_acq PRIVATE ${HOST_FLAGS}
  "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_gd32.h" "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
  "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
target_compile_definitions(test_settings_acq PRIVATE BATTERY_HOST_TEST)
target_link_options(test_settings_acq PRIVATE -fsanitize=address,undefined)
set_target_properties(test_settings_acq PROPERTIES C_STANDARD 11)
add_test(NAME settings_acq COMMAND test_settings_acq)
# The same file under our gateware's core (gw_model.cmake): the trigger block applied, collected and changed
function(gw_settings_test t model)
  add_executable(test_${t} test_settings_acq.c ../src/settings.c ../src/decode_scpi.c ../src/decode_csv.c ../src/scpi.c ${DECODE_SOURCES} ${SCOPE_SOURCES} ../src/settings_record.c
    ../src/settings_level.c ../src/settings_log.c ../src/crc32.c ../src/meterfmt.c ../src/meterloop.c ../src/meterclamp.c ../src/meteralarm.c ../src/battery.c ../src/textwin.c)
  target_include_directories(test_${t} PRIVATE ../src)
  target_compile_options(test_${t} PRIVATE ${HOST_FLAGS}
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_gd32.h" "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
  target_compile_definitions(test_${t} PRIVATE BATTERY_HOST_TEST GW_HARNESS GW_BUILD_ID=${GW_BUILD_ID}U ${ARGN})
  target_link_libraries(test_${t} PRIVATE ${model})
  target_link_options(test_${t} PRIVATE -fsanitize=address,undefined)
  set_target_properties(test_${t} PROPERTIES C_STANDARD 11)
  add_test(NAME ${t} COMMAND test_${t})
endfunction()
if(TARGET gw_model)
  gw_settings_test(gw_settings gw_model_quick)
else()
  add_test(NAME gw_settings COMMAND ${CMAKE_COMMAND} -E echo "gw_settings skipped: ${GW_MODEL_SKIP}")
  set_tests_properties(gw_settings PROPERTIES SKIP_REGULAR_EXPRESSION "skipped")
endif()

# scope.c's interleave trims (B3, B4-B7, 5A, D0) on a fake FPGA
add_executable(test_scope_ilv test_scope_ilv.c ../src/scope.c ../src/scope_hw.c ../src/scope_hw_fh.c ../src/topbase.c ../src/sinc.c ../src/scope_hw_stock.c ../src/cal.c ../src/boardmap.c ../src/timebase.c ../src/vdiv.c ../src/screenfreq.c ../src/ilv.c ../src/ctrfilter.c)
target_include_directories(test_scope_ilv PRIVATE ../src)
target_compile_options(test_scope_ilv PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
  "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
target_link_options(test_scope_ilv PRIVATE -fsanitize=address,undefined)
set_target_properties(test_scope_ilv PROPERTIES C_STANDARD 11)
add_test(NAME scope_ilv COMMAND test_scope_ilv)

# selfcal.c on a model of the scope's two ADC halves and position DAC: the zero and image steps, refusals, restore
add_executable(test_selfcal test_selfcal.c ../src/selfcal.c ../src/ilv.c)
target_include_directories(test_selfcal PRIVATE ../src)
target_compile_options(test_selfcal PRIVATE ${HOST_FLAGS})
target_link_options(test_selfcal PRIVATE -fsanitize=address,undefined)
set_target_properties(test_selfcal PROPERTIES C_STANDARD 11)
add_test(NAME selfcal COMMAND test_selfcal)

# :SYSTem:TRIM through scpi.c over selfcal.c on a flat 0 V model
add_executable(test_selfcal_scpi test_selfcal_scpi.c ../src/selfcal_scpi.c ../src/selfcal.c ../src/scpi.c ../src/ilv.c ../src/oscfmt.c)
target_include_directories(test_selfcal_scpi PRIVATE ../src)
target_compile_options(test_selfcal_scpi PRIVATE ${HOST_FLAGS})
target_link_options(test_selfcal_scpi PRIVATE -fsanitize=address,undefined)
set_target_properties(test_selfcal_scpi PROPERTIES C_STANDARD 11)
add_test(NAME selfcal_scpi COMMAND test_selfcal_scpi)

# The same with the real scope.c, deepread.c and gen.c on a fake FPGA and this unit's record (skipped without the dump):
# every setting back after a run, a refusal and a cancel
add_executable(test_selfcal_hw test_selfcal_hw.c ../src/selfcal_hw.c ../src/selfcal.c ../src/scope.c ../src/scope_hw.c ../src/scope_hw_fh.c ../src/topbase.c ../src/sinc.c ../src/scope_hw_stock.c ../src/deepread.c fake_link.c ../src/wav_calc.c
  ../src/trigout.c ../src/gen.c ../src/genwave.c ../src/genuser.c ../src/cal.c ../src/boardmap.c ../src/model.c ../src/timebase.c ../src/vdiv.c ../src/screenfreq.c ../src/ilv.c ../src/ctrfilter.c)
target_include_directories(test_selfcal_hw PRIVATE ../src)
target_compile_options(test_selfcal_hw PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
  "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
target_compile_definitions(test_selfcal_hw PRIVATE FLASH_DUMP="${FLASH_DUMP}")
target_link_options(test_selfcal_hw PRIVATE -fsanitize=address,undefined)
set_target_properties(test_selfcal_hw PROPERTIES C_STANDARD 11)
add_test(NAME selfcal_hw COMMAND test_selfcal_hw)
set_tests_properties(selfcal_hw PROPERTIES SKIP_RETURN_CODE 77)

# gen.c's square: stock's engine below 10 kHz, the pulse table from there up, on a fake FPGA
add_executable(test_gen_square test_gen_square.c ../src/gen.c ../src/genwave.c ../src/genuser.c ../src/cal.c ../src/boardmap.c ../src/model.c)
# gen.c with the host's arbitrary table: played at rate / points, kept across shapes
add_executable(test_gen_user test_gen_user.c ../src/gen.c ../src/genwave.c ../src/genuser.c ../src/cal.c ../src/boardmap.c ../src/model.c)
# trigout.c with it: Gen Out lent to the trigger's pulse, its level never below 0 V
add_executable(test_trigout test_trigout.c ../src/trigout.c ../src/gen.c ../src/genwave.c ../src/genuser.c ../src/cal.c ../src/boardmap.c ../src/model.c)
target_link_libraries(test_trigout PRIVATE m)
foreach(t gen_square gen_user trigout)
  target_include_directories(test_${t} PRIVATE ../src)
  target_compile_options(test_${t} PRIVATE ${HOST_FLAGS} "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_fpga.h"
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/fake_scope_env.h")
  target_link_options(test_${t} PRIVATE -fsanitize=address,undefined)
  set_target_properties(test_${t} PROPERTIES C_STANDARD 11)
  add_test(NAME ${t} COMMAND test_${t})
endforeach()

# genuser.c: the host's arbitrary table (SOUR:ARB:DATA), its limits and the DDS table it fills
add_executable(test_genuser test_genuser.c ../src/genuser.c)
target_include_directories(test_genuser PRIVATE ../src)
target_compile_options(test_genuser PRIVATE ${HOST_FLAGS})
target_link_options(test_genuser PRIVATE -fsanitize=address,undefined)
set_target_properties(test_genuser PROPERTIES C_STANDARD 11)
add_test(NAME genuser COMMAND test_genuser)

# genwave.c: the generator's library shapes and their maths
add_executable(test_genwave test_genwave.c ../src/genwave.c)
target_include_directories(test_genwave PRIVATE ../src)
target_compile_options(test_genwave PRIVATE ${HOST_FLAGS})
target_link_options(test_genwave PRIVATE -fsanitize=address,undefined)
set_target_properties(test_genwave PROPERTIES C_STANDARD 11)
add_test(NAME genwave COMMAND test_genwave)

# ctrfilter.c: which counter read to believe
add_executable(test_ctrfilter test_ctrfilter.c ../src/ctrfilter.c)
target_include_directories(test_ctrfilter PRIVATE ../src)
target_compile_options(test_ctrfilter PRIVATE ${HOST_FLAGS})
target_link_options(test_ctrfilter PRIVATE -fsanitize=address,undefined)
set_target_properties(test_ctrfilter PROPERTIES C_STANDARD 11)
add_test(NAME ctrfilter COMMAND test_ctrfilter)

# docs/keys-*.svg against tools/gen_key_svg.py's data (full: a doc check, not a firmware one)
add_test(NAME keys_svg COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_keys_svg.py)

# The scope's flow control against the BLE bridge's real flow.h and fifo.h (bridge/main), on a model of the wire
# and a slow radio: a screenshot reply whole, nothing lost at the bridge
add_executable(test_flow_link test_flow_link.c ../src/uart_scpi.c ../src/reply_rd.c ../src/uart_rx.c ../src/uart_flow.c ../src/line_rx.c ../src/log.c
  ../src/scpi.c ../src/uart_baud.c)
target_include_directories(test_flow_link PRIVATE ../src ../bridge/main)
target_compile_options(test_flow_link PRIVATE ${HOST_FLAGS})
target_link_options(test_flow_link PRIVATE -fsanitize=address,undefined)
set_target_properties(test_flow_link PROPERTIES C_STANDARD 11)
add_test(NAME flow_link COMMAND test_flow_link)
# The bridge's clock sync (bridge/main/clocksync.h) against the scope's :SYSTem:CLOCk:SYNC?
add_executable(test_clocksync test_clocksync.c ../src/clock_scpi.c ../src/clock.c ../src/scpi.c)
target_include_directories(test_clocksync PRIVATE ../src ../bridge/main)
target_compile_options(test_clocksync PRIVATE ${HOST_FLAGS})
target_link_options(test_clocksync PRIVATE -fsanitize=address,undefined)
set_target_properties(test_clocksync PROPERTIES C_STANDARD 11)
add_test(NAME clocksync COMMAND test_clocksync)

# The bridge's own host tests (bridge/test): its XON/XOFF and FIFO against a model of the scope, the identities its update
# self-test accepts, the B64 line decoder and the reply wait
foreach(t flow idn b64rx replywait)
  add_executable(test_bridge_${t} ../bridge/test/test_${t}.c)
  target_include_directories(test_bridge_${t} PRIVATE ../bridge/main)
  target_compile_options(test_bridge_${t} PRIVATE ${HOST_FLAGS})
  target_link_options(test_bridge_${t} PRIVATE -fsanitize=address,undefined)
  set_target_properties(test_bridge_${t} PROPERTIES C_STANDARD 11)
  add_test(NAME bridge_${t} COMMAND test_bridge_${t})
endforeach()

# The host tools (tools/host/, tools/oscupdate.py, tools/c3update.py) offline, in this repo's .venv
# (uv venv && uv pip install -r tools/requirements.txt) or with -DTOOLS_PYTHON=<python>; skipped without it
set(TOOLS_PYTHON ${CMAKE_CURRENT_SOURCE_DIR}/../.venv/bin/python CACHE FILEPATH "Python with tools/requirements.txt")
if(EXISTS ${TOOLS_PYTHON})
  add_test(NAME gw_pins COMMAND ${TOOLS_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/test_gw_pins.py)
  add_test(NAME gw_build COMMAND ${TOOLS_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/test_gw_build.py)
  add_test(NAME gw_bench COMMAND ${TOOLS_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/test_gw_bench.py)
  add_test(NAME gateware COMMAND ${TOOLS_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/test_gateware.py $<TARGET_FILE:test_gateware_server>)
  add_test(NAME i2cbench COMMAND ${TOOLS_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/test_i2cbench.py $<TARGET_FILE:i2c_source_host>)
  add_test(NAME mbdiag_python COMMAND ${TOOLS_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/test_mbdiag.py)
  foreach(t oscupdate c3update hds25s adctiming open_idn givenback viewcheck featcheck gencheck)
    add_test(NAME ${t} COMMAND ${TOOLS_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/test_${t}.py)
  endforeach()
else()
  message(STATUS "host tool tests skipped: no Python at ${TOOLS_PYTHON}")
endif()

# The composite USB device (docs/internals.md "Composite USB"): descriptors, FAT image, mass-storage state machine
add_executable(test_usb_desc test_usb_desc.c ../src/usb_desc.c)
add_executable(test_vfat test_vfat.c ../src/vfat.c ../src/clock.c)
add_executable(test_msc test_msc.c ../src/msc.c)
add_executable(test_usb_files test_usb_files.c ../src/usb_files.c ../src/vfat.c ../src/msc.c ../src/textwin.c ../src/log.c ../src/shots.c ../src/scrpng.c
  ../src/png_enc.c ../src/dataflash.c ../src/dataflash_policy.c ../src/settings_log.c ../src/crc32.c ../src/mlog.c ../src/waves.c
  ../src/logcsv.c ../src/clock.c ../src/dlog.c)
add_executable(test_scpi_chan test_scpi_chan.c ../src/scpi_chan.c ../src/scpi.c)
add_executable(test_zoyi_scpi test_zoyi_scpi.c ../src/zoyi_scpi.c ../src/vdiv.c ../src/wav_calc.c ../src/topbase.c ../src/scpi.c ../src/oscfmt.c)
target_include_directories(test_zoyi_scpi PRIVATE ../bridge/main)  # the bridge's RSSI tag, rssitag.h
target_compile_definitions(test_zoyi_scpi PRIVATE FLASH_FOR_APP)  # scpi.c's set hook, as the main image builds it
add_executable(test_menu_scpi test_menu_scpi.c ../src/menu_scpi.c ../src/trigout.c ../src/scpi.c ../src/oscfmt.c
  ../src/meterloop.c ../src/meterclamp.c ../src/meteralarm.c ../src/meterfmt.c)
foreach(t usb_desc vfat msc usb_files scpi_chan zoyi_scpi menu_scpi)
  target_include_directories(test_${t} PRIVATE ../src)
  target_compile_options(test_${t} PRIVATE ${HOST_FLAGS})
  target_link_options(test_${t} PRIVATE -fsanitize=address,undefined)
  set_target_properties(test_${t} PROPERTIES C_STANDARD 11)
  add_test(NAME ${t} COMMAND test_${t})
endforeach()

add_test(NAME vfat_image COMMAND test_vfat ${CMAKE_CURRENT_BINARY_DIR}/vfat-out)
add_test(NAME vfat_read COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/test_vfat.py ${CMAKE_CURRENT_BINARY_DIR}/vfat-out)
set_tests_properties(vfat_image PROPERTIES FIXTURES_SETUP vfat_images)
set_tests_properties(vfat_read PROPERTIES FIXTURES_REQUIRED vfat_images)

# Label "full": slow, or needing the unit's flash dump. CI runs `ctest -LE full`;
# tools/release_check.sh runs everything before a release (owner, 2026-11-30).
set(FULL_TESTS keys_svg cal layout selfcal_hw dataflash_store_full decode_fuzz_full)  # shots and loader_update run in CI: the only power-cut checks of their kind
foreach(i 0 1 2 3 4 5 levels)
  list(APPEND FULL_TESTS scope_vdiv_${i})
endforeach()
if(TARGET ui_preview)
  list(APPEND FULL_TESTS ui_preview ui_preview_png ui_bands)
endif()
set_tests_properties(${FULL_TESTS} PROPERTIES LABELS full)

# Every test (the Python ones read src/layout.h through tools/oslayout.py) sees the board
get_property(ALL_TESTS DIRECTORY PROPERTY TESTS)
set_tests_properties(${ALL_TESTS} PROPERTIES ENVIRONMENT_MODIFICATION "FREEHDS_BOARD=set:${FREEHDS_BOARD}")
# tools/re/backup.py reads the 512 KB boards alone (the 1 MB board has its own backup, hds242s/tools/first_install/)
if(TEST backup)
  set_tests_properties(backup PROPERTIES ENVIRONMENT_MODIFICATION "FREEHDS_BOARD=set:HDS25S")
endif()

# fft.c against a direct DFT (the scope's FFT view)
add_executable(test_fft test_fft.c ../src/fft.c ../src/genwave.c)
target_include_directories(test_fft PRIVATE ../src)
target_compile_options(test_fft PRIVATE ${HOST_FLAGS})
target_link_options(test_fft PRIVATE -fsanitize=address,undefined)
set_target_properties(test_fft PROPERTIES C_STANDARD 11)
add_test(NAME fft COMMAND test_fft)
# xy.c: the X-Y picture and the component tester's analysis
add_executable(test_xy test_xy.c ../src/xy.c ../src/fft.c ../src/genwave.c)
target_include_directories(test_xy PRIVATE ../src)
target_compile_options(test_xy PRIVATE ${HOST_FLAGS})
target_link_options(test_xy PRIVATE -fsanitize=address,undefined)
target_link_libraries(test_xy PRIVATE m)
set_target_properties(test_xy PROPERTIES C_STANDARD 11)
add_test(NAME xy COMMAND test_xy)

if(FREEHDS_BOARD STREQUAL "HDS242S_V12")
  add_executable(test_mbdiag test_mbdiag.c ../src/mbdiag.c ../src/mbdiag_app.c ../src/mbdiag_view.c
    ../src/mbdiag_scpi.c ../src/scpi.c ../src/decode/modbus.c ../src/log.c ../src/dlog_app.c
    ${UI_SOURCES})
  target_include_directories(test_mbdiag PRIVATE ../src)
  target_compile_options(test_mbdiag PRIVATE ${HOST_FLAGS})
  target_link_options(test_mbdiag PRIVATE -fsanitize=address,undefined)
  set_target_properties(test_mbdiag PROPERTIES C_STANDARD 11)
  add_test(NAME mbdiag COMMAND test_mbdiag)
endif()

# The long ones and their seconds (a full run on 8 threads, 2026-12-20): ctest starts them first, longest first, so that
# none is left running alone at the end. All the others are labelled "quick": `ctest -L quick` is the everyday run. A new
# test of 14 s or more goes in here; the numbers only order them.
set(LONG_TESTS
  gw_fast_slow 79 gw_meas_fine_rate 74 gw_fast_slow_persist 24 gw_scope_older_readout 22
  gw_fast_persist_settings 62 gwinstall_full_auto 54 gwinstall_full_install 54 gw_fast_rate 48 gw_scpi_mdep_told 43
  gw_fast_persist_moves 42 gw_scpi_steady_origin 39 gw_selfcal_zero 39 gw_meas_auto_open 38 gw_fast_kept 37
  gw_fast_stops 37 gw_meas_mid_capture 34 gw_selfcal_image 34 gw_fast_persist 33 gw_fault 33
  gw_scope_older_unseen 33 gw_meas_auto_sine 32 gw_trig 32 gw_scope_unseen 31 gw_meas_amplitudes 30
  gw_fast_glitch 28 gwinstall 27 gw_scpi_read_while_stopping_lease_no_record 26 gw_scope_delayed 25 gw_display 24
  gw_scpi_points_long 18 gw_scpi_between_channels 60 i2cbench 25
  gw_fast_older_glitch 24 gw_meas_whole_running 23 gw_refs 22 gw_fast_glitch_quick 21 gw_scpi_data_running 21
  gw_scope_boot_500mv 20 mlog 20 gw_fast_place 19 fpgaflash_full 16 gw_meas_hires_small 16 gw_scope_captures 16
  gw_scpi_trigger_words_mdep_view_axis 16 gw_harness 15 gw_meas_counters 15 gw_meas_hires 15
  gw_scope_older_captures 15 gw_scpi_after_change 15 gw_meas_hires_live 14 gw_zoom_zoom 14
  gw_hires_edges 70 gw_hires_levels 70 gw_hires_tones 60 gw_hires_limits 20 gw_hires_noise 15)
set(long "")
while(LONG_TESTS)
  list(POP_FRONT LONG_TESTS name seconds)
  if(TEST ${name})
    set_tests_properties(${name} PROPERTIES COST ${seconds})
    list(APPEND long ${name})
  endif()
endwhile()
get_property(quick_tests DIRECTORY PROPERTY TESTS)
list(REMOVE_ITEM quick_tests ${long} ${FULL_TESTS})
set_tests_properties(${quick_tests} PROPERTIES LABELS quick)
set_property(TEST ${GW_TESTS} gw_settings APPEND PROPERTY LABELS model)  # on the gateware's model: release_check.sh
