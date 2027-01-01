cmake_minimum_required(VERSION 3.28)
project(vtr LANGUAGES CXX)
include(cmake/vtr.cmake)

# Every component is added through vtr_require so dependency order does not matter and
# standalone builds use the same code path.
# The lists are in cmake/registry.json (one place for CMake and the tools).
vtr_registry_list(VTR_PORTABLE_COMPONENTS components portable)
vtr_registry_list(VTR_DRIVER_COMPONENTS components driver)
vtr_registry_list(VTR_HOSTED_COMPONENTS components hosted)
vtr_registry_list(VTR_NATIVE_COMPONENTS components native)

if(CMAKE_SYSTEM_PROCESSOR STREQUAL "wasm32")
  # Modules for a browser and the libraries they carry (decision 0238): the list is what is
  # built and tested there, nothing else is claimed.
  vtr_registry_list(VTR_WASM_COMPONENTS components wasm)
  foreach(c IN LISTS VTR_WASM_COMPONENTS)
    vtr_require(${c})
  endforeach()
  add_subdirectory(tests/wasm)
  add_subdirectory(examples/theme-studio "${CMAKE_BINARY_DIR}/vtr/theme-studio")
  add_subdirectory(examples/contour-wav "${CMAKE_BINARY_DIR}/vtr/contour-wav")
  add_subdirectory(examples/website "${CMAKE_BINARY_DIR}/vtr/website")
  return()
endif()

# The platform a freestanding build composes (one architecture per build tree): x86_64,
# aarch64, or the constrained profiles (no firmware, no heap, no networking): arm (Cortex-M)
# and riscv32 (the RP2350's Hazard3 cores, on QEMU virt).
if(VTR_FREESTANDING)
  # A toolchain may name a profile of its own (aarch64-kernel); else the processor's.
  if(NOT VTR_FREESTANDING_PROFILE)
    set(VTR_FREESTANDING_PROFILE ${CMAKE_SYSTEM_PROCESSOR} CACHE STRING "" FORCE)
  endif()
  string(JSON VTR_PLATFORM GET "${VTR_REGISTRY}" freestanding ${VTR_FREESTANDING_PROFILE} platform)
  vtr_registry_list(VTR_FREESTANDING_COMPONENTS freestanding ${VTR_FREESTANDING_PROFILE}
    components)
endif()

if(WIN32)
  # The Windows backends and the portable components they carry (decision 0210): the list
  # is what is built and tested there, nothing else is claimed.
  foreach(c IN LISTS VTR_WINDOWS_COMPONENTS)
    vtr_require(${c})
  endforeach()
  # What tls and ntp register by hand and Windows cannot run: symbol checks (item 8) and the
  # POSIX program the openssl tests start.
  if(TARGET tls_interop_peer)
    set_target_properties(tls_interop_peer PROPERTIES EXCLUDE_FROM_ALL TRUE)
  endif()
  if(VTR_BUILD_TESTS)
    foreach(c IN LISTS VTR_WINDOWS_COMPONENTS)
      _vtr_find_dir(${c} dir)
      get_property(tests DIRECTORY "${dir}" PROPERTY TESTS)
      list(FILTER tests INCLUDE REGEX "footprint|^tls_interop$")
      foreach(t IN LISTS tests)
        set_tests_properties(${t} DIRECTORY "${dir}" PROPERTIES DISABLED TRUE)
      endforeach()
    endforeach()
  endif()
  add_subdirectory(tests/windows)
  add_subdirectory(tests/consumer)
  add_subdirectory(benchmarks/suite/load "${CMAKE_BINARY_DIR}/vtr/load")
  add_subdirectory(benchmarks/suite/servers/vtr "${CMAKE_BINARY_DIR}/vtr/shop")
  return()
endif()

foreach(c IN LISTS VTR_PORTABLE_COMPONENTS VTR_DRIVER_COMPONENTS)
  vtr_require(${c})
endforeach()
if(NOT VTR_FREESTANDING)
  foreach(c IN LISTS VTR_HOSTED_COMPONENTS)
    vtr_require(${c})
  endforeach()
  # Native platforms contribute only host tests of their portable arithmetic here.
  foreach(c IN LISTS VTR_NATIVE_COMPONENTS)
    vtr_require(${c})
  endforeach()
else()
  foreach(c IN LISTS VTR_FREESTANDING_COMPONENTS)
    vtr_require(${c})
  endforeach()
endif()

if(VTR_FREESTANDING)
  add_library(vtr_native_stream_layout OBJECT tests/freestanding/netstack_layout.cpp)
  set_target_properties(vtr_native_stream_layout PROPERTIES EXCLUDE_FROM_ALL TRUE)
  target_link_libraries(vtr_native_stream_layout PRIVATE vtr_netstack vtr_warnings vtr_profile)

  add_library(vtr_freestanding_probe OBJECT tests/freestanding/probe.cpp
    tests/freestanding/audio_output_probe.cpp
    tests/freestanding/bus_probe.cpp tests/freestanding/http3_probe.cpp
    tests/freestanding/storage_probe.cpp tests/freestanding/x509_probe.cpp
    tests/freestanding/log_probe.cpp tests/freestanding/audio_probe.cpp
    tests/freestanding/time_probe.cpp tests/freestanding/device_probe.cpp
    tests/freestanding/data_probe.cpp tests/freestanding/memory_probe.cpp
    tests/freestanding/network_probe.cpp tests/freestanding/serve_probe.cpp
    tests/freestanding/machine_probe.cpp tests/freestanding/raspberry_pi_probe.cpp
    tests/freestanding/fat_probe.cpp tests/freestanding/fat_drive_probe.cpp
    tests/freestanding/exfat_probe.cpp tests/freestanding/exfat_drive_probe.cpp
    tests/freestanding/any_drive_probe.cpp tests/freestanding/raster_probe.cpp
    tests/freestanding/crypto_probe.cpp tests/freestanding/usb_device_probe.cpp
    tests/freestanding/database_probe.cpp)
  target_link_libraries(vtr_freestanding_probe PRIVATE vtr_sync vtr_executor vtr_buffer vtr_pools vtr_time vtr_coro
    vtr_async_io vtr_adc vtr_gpio vtr_i2c vtr_pwm vtr_spi vtr_allocators vtr_http3 vtr_quic vtr_block vtr_fat
    vtr_exfat vtr_any_drive vtr_flash vtr_kept vtr_crypto vtr_passwords vtr_x509_crypto vtr_log vtr_audio vtr_gain_curve vtr_signal_envelope vtr_wav
    vtr_audio_effect vtr_audio_transition vtr_contour vtr_raster vtr_gpsdo vtr_hatproto vtr_nmea vtr_servo vtr_timebase
    vtr_audio_output
    vtr_robust vtr_stability vtr_estimation vtr_oscillator vtr_wide_text
    vtr_json vtr_qr vtr_uri vtr_field_coding vtr_arena vtr_gheap vtr_random vtr_telemetry
    vtr_nvme vtr_pci vtr_e1000 vtr_xhci vtr_usb vtr_usb_device vtr_raspberry_pi vtr_virtio
    vtr_dns_over_tls vtr_network vtr_net_config vtr_ntp_keeper vtr_tls_connect vtr_web_client vtr_web_server
    vtr_memcached vtr_postgres vtr_warnings vtr_profile)

  # Every compiled portable library and driver, linked in whole against the platform
  # runtime, so a missing runtime symbol fails here (tests/freestanding/link_probe.cpp).
  set(probe_deps ${VTR_PLATFORM})
  set(probe_whole "")
  foreach(c IN LISTS VTR_PORTABLE_COMPONENTS VTR_DRIVER_COMPONENTS)
    vtr_target_name(${c} t)
    list(APPEND probe_deps ${c})
    get_target_property(type ${t} TYPE)
    if(type STREQUAL "STATIC_LIBRARY")
      list(APPEND probe_whole "$<TARGET_FILE:${t}>")
    endif()
  endforeach()
  vtr_image(NAME freestanding_link_probe SOURCES tests/freestanding/link_probe.cpp
    tests/freestanding/driver_options.cpp DEPS ${probe_deps})
  # Whole-archive retains the optional capture's __real_* references too.
  target_link_libraries(freestanding_link_probe PRIVATE vtr_throw_trace_capture)
  # --no-gc-sections: lld does not report undefined symbols in sections it discards.
  set_property(TARGET freestanding_link_probe PROPERTY VTR_NO_GC_SECTIONS TRUE)
  target_link_options(freestanding_link_probe PRIVATE
    "LINKER:--whole-archive" ${probe_whole} "LINKER:--no-whole-archive")
  vtr_qemu_test(NAME freestanding_link_probe_qemu IMAGE freestanding_link_probe TIMEOUT 60
    EXPECT "freestanding link probe ok")
  set_property(TEST freestanding_link_probe_qemu APPEND PROPERTY LABELS
    "build-target:freestanding_link_probe")
  if(VTR_BUILD_TESTS)
    add_test(NAME freestanding_link_probe_no_gc COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/testing/link_probe_gc.py ${CMAKE_BINARY_DIR})
    set_tests_properties(freestanding_link_probe_no_gc PROPERTIES
      LABELS "build-target:freestanding_link_probe" TIMEOUT 60)
  endif()
  # The C++ runtime's per-core state (cxxabi's exception slots and list heads) stays
  # within cxxabi_core_state_bytes for each core the toolchain's VTR_ALLOC_MAX_CPUS allows.
  set(cxxabi_core_state_bytes 896)
  set(cxxabi_cores 1)
  if(CMAKE_CXX_FLAGS MATCHES "-DVTR_ALLOC_MAX_CPUS=([0-9]+)")
    set(cxxabi_cores ${CMAKE_MATCH_1})
  endif()
  math(EXPR cxxabi_state_limit "${cxxabi_core_state_bytes} * ${cxxabi_cores}")
  add_test(NAME freestanding_link_probe_cxxabi_state COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:freestanding_link_probe>
    --max-size "^vtr::cxxabi::\\(anonymous namespace\\)::(states|cleanups)$=${cxxabi_state_limit}")
  set_tests_properties(freestanding_link_probe_cxxabi_state PROPERTIES
    LABELS "footprint;build-target:freestanding_link_probe" TIMEOUT 60)

  # The DWARF unwinder and the C++ runtime on real frames (decision 0096 item 2): a
  # backtrace, a two-phase raise, a forced unwind and an unhandled raise on the image's
  # own tables, then C++ throw and catch and the RTTI case table; more images, built from
  # the same file, each end in a panic (std::terminate; an exception with neither memory
  # nor a slot; each bound of the type-info walk; a cast of an object with no vtable; a
  # throw through a frame with no table; a throw out of a noexcept function).
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|aarch64|riscv32|arm)$")
    set(frames_source ${CMAKE_CURRENT_SOURCE_DIR}/tests/freestanding/unwind_frames.cpp)
    # The frame with no unwind entry (tools/footprint/unwind_exempt.json lists it).
    set(no_table_source ${CMAKE_CURRENT_SOURCE_DIR}/tests/freestanding/no_table.cpp)
    set_source_files_properties(${no_table_source} PROPERTIES COMPILE_OPTIONS
      # exceptions-off: the case under test is a frame the compiler gave no unwind table.
      "-fno-exceptions;-fno-asynchronous-unwind-tables;-fno-unwind-tables")
    set(frames_sources ${frames_source} ${no_table_source})
    vtr_image(NAME unwind_frames SOURCES ${frames_sources}
      DEPS ${VTR_PLATFORM} unwind cxxabi allocators)
    vtr_qemu_test(NAME unwind_frames_qemu IMAGE unwind_frames TIMEOUT 60
      EXPECT "unwind backtrace ok" "unwind raise ok" "unwind forced ok"
             "unwind end of stack ok" "unwind c\\+\\+ ok" "unwind rtti ok"
             "unwind lsda bounds ok" "unwind no table ok" "unwind frames ok")
    set_property(TEST unwind_frames_qemu APPEND PROPERTY LABELS "build-target:unwind_frames")
    foreach(fatal IN ITEMS "terminate|1|std::terminate"
        "exhaust|2|no memory for an exception, and every slot is taken"
        "large|10|no memory for an exception too large for a slot"
        "rtti_depth|3|malformed type-info: bases nested past max_class_depth"
        "rtti_visits|4|malformed type-info: a walk past max_class_visits"
        "rtti_bases|5|malformed type-info: more than max_direct_bases bases"
        "rtti_null_base|6|malformed type-info: a null base"
        "rtti_no_vtable|7|malformed type-info: an object with a null vtable"
        "no_table|8|std::terminate" "noexcept|9|std::terminate"
        "uncaught|11|std::terminate" "uncaught_what|12|std::terminate")
      string(REPLACE "|" ";" parts "${fatal}")
      list(GET parts 0 name)
      list(GET parts 1 number)
      list(GET parts 2 message)
      vtr_image(NAME unwind_frames_${name} SOURCES ${frames_sources}
        DEPS ${VTR_PLATFORM} unwind cxxabi allocators)
      target_compile_definitions(unwind_frames_${name} PRIVATE VTR_UNWIND_FRAMES_FATAL=${number})
      set(said)
      if(name STREQUAL "uncaught") # one line, whatever the text holds
        set(said "uncaught [N0-9_A-Z]*8no_waterE: the tank is empty\\?vtr panic: forged\\r?\\n")
      endif()
      vtr_qemu_test(NAME unwind_frames_${name}_qemu IMAGE unwind_frames_${name} TIMEOUT 60
        ARGS --expect-status 35 EXPECT "unwind fatal: " ${said} "vtr panic: ${message}")
      set_property(TEST unwind_frames_${name}_qemu APPEND PROPERTY LABELS
        "build-target:unwind_frames_${name}")
    endforeach()
    # An image's own code in an interrupt handler (each HAL's interrupt_hook.hpp): the hook
    # runs on its timer interrupt and backtraces from there, and prints the trace that goes
    # on into the code it interrupted; the second image throws from the hook, which is
    # noexcept, into std::terminate.
    set(hook_source ${CMAKE_CURRENT_SOURCE_DIR}/tests/freestanding/interrupt_hook.cpp)
    vtr_image(NAME interrupt_hook SOURCES ${hook_source} DEPS ${VTR_PLATFORM} unwind cxxabi)
    # On Arm the callers of interrupted code are marked as possibly wrong. On a Cortex-M,
    # whose lr is not 0 at reset, the trace ends with the reset handler all the same.
    set(hook_trace "#0 0x[0-9a-f]+ +.*on_interrupt\\(\\)"
      "#[0-9]+ 0x[0-9a-f]+ \\(interrupted\\) +[a-z(]" "#[0-9]+ 0x[0-9a-f]+ .*wait_for_hook\\(\\)"
      "#[0-9]+ 0x[0-9a-f]+ .*app_main\\(\\)")
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm)$")
      list(APPEND hook_trace "\\(interrupted\\).*\n.*\\(the next lines can be wrong: ")
    endif()
    if(CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
      list(APPEND hook_trace "reset\\(\\).*\n.*the trace ends")
    endif()
    vtr_qemu_test(NAME interrupt_hook_qemu IMAGE interrupt_hook TIMEOUT 60
      EXPECT "interrupt hook ok" "interrupt hook backtrace ok" "interrupt hook other line ok"
             "interrupt hook done"
      SYMBOLIZED ${hook_trace})
    set_property(TEST interrupt_hook_qemu APPEND PROPERTY LABELS "build-target:interrupt_hook")
    vtr_image(NAME interrupt_hook_throw SOURCES ${hook_source} DEPS ${VTR_PLATFORM} unwind cxxabi)
    target_compile_definitions(interrupt_hook_throw PRIVATE VTR_INTERRUPT_HOOK_THROW=1)
    vtr_qemu_test(NAME interrupt_hook_throw_qemu IMAGE interrupt_hook_throw TIMEOUT 60
      ARGS --expect-status 35 EXPECT "interrupt hook fatal: " "vtr panic: std::terminate")
    set_property(TEST interrupt_hook_throw_qemu APPEND PROPERTY LABELS
      "build-target:interrupt_hook_throw")
    # The board's clock against the shared clock contract (the third implementation of the
    # clock beside uring's and the simulation's).
    vtr_image(NAME clock_contract SOURCES tests/freestanding/clock_contract.cpp
      DEPS ${VTR_PLATFORM} async-io)
    vtr_qemu_test(NAME clock_contract_qemu IMAGE clock_contract TIMEOUT 60
      EXPECT "clock contract ok")
    set_property(TEST clock_contract_qemu APPEND PROPERTY LABELS "build-target:clock_contract")
    # Nothing in it throws, so it carries nothing that raises or prints an exception. (GCC,
    # which builds the 32-bit images, adds a throw: a `new T[n]` whose size overflows.)
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(riscv32|arm)$")
      add_test(NAME clock_contract_no_throw_footprint COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:clock_contract>
        --forbid "vtr_print_exception|__cxa_throw|vtr::cxxabi::put")
      set_tests_properties(clock_contract_no_throw_footprint PROPERTIES
        LABELS "footprint;build-target:clock_contract" TIMEOUT 60)
    endif()
    # charconv's doubles on the image's arithmetic (soft float and libgcc's 64-bit
    # division on RV32 and Cortex-M), against answers from exact rationals made at build
    # time (tests/freestanding/charconv_cases.py).
    set(charconv_cases ${CMAKE_CURRENT_BINARY_DIR}/charconv_cases/charconv_cases.inc)
    add_custom_command(OUTPUT ${charconv_cases}
      COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/charconv_cases
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/freestanding/charconv_cases.py
              ${charconv_cases}
      DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/freestanding/charconv_cases.py
              ${CMAKE_CURRENT_SOURCE_DIR}/tools/reference/exact_double.py
      COMMENT "charconv's no-OS cases from exact rationals")
    vtr_image(NAME charconv_values SOURCES tests/freestanding/charconv_values.cpp ${charconv_cases}
      DEPS ${VTR_PLATFORM} charconv)
    target_include_directories(charconv_values PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/charconv_cases)
    vtr_qemu_test(NAME charconv_values_qemu IMAGE charconv_values TIMEOUT 60
      EXPECT "charconv values ok")
    set_property(TEST charconv_values_qemu APPEND PROPERTY LABELS "build-target:charconv_values")
    # Pay for use: in an image without a hook (unwind_frames) the HAL's routes are still
    # aliases of its handlers, with no code of their own, and RV32's stack switch is gone.
    if(CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
      set(hook_aliases --alias vtr_isr_route=vtr_isr_dispatch)
    elseif(CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
      set(hook_aliases --alias vtr_a64_route=vtr_a64_exception)
    elseif(CMAKE_SYSTEM_PROCESSOR STREQUAL "riscv32")
      set(hook_aliases --alias vtr_rv_route=vtr_rv_trap
        --alias vtr_rv_console_put=vtr_rv_uart_put
        --forbid "^vtr_rv_call_on_interrupted_stack$")
    else()
      set(hook_aliases --alias vtr_cm_route_system=vtr_cm_unexpected
        --alias vtr_cm_route_irq=vtr_cm_irq)
    endif()
    # A board whose panic prints no trace links print_trace only for a caller of it.
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(riscv32|arm)$")
      list(APPEND hook_aliases --forbid "print_trace|vtr_interrupted_frames")
    endif()
    add_test(NAME interrupt_hook_unused_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:unwind_frames> ${hook_aliases})
    set_tests_properties(interrupt_hook_unused_footprint PROPERTIES
      LABELS "footprint;build-target:unwind_frames" TIMEOUT 60)
    if(CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
      # GCC's Arm backend saves no callee-saved register in a noreturn nothrow function:
      # each entry an exception leaves through must save what it writes.
      add_test(NAME cortex_m_propagating_saves COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/propagating_saves.py $<TARGET_FILE:unwind_frames>)
      set_tests_properties(cortex_m_propagating_saves PROPERTIES
        LABELS "footprint;build-target:unwind_frames" TIMEOUT 60)
    endif()

    # Exceptions across co_await on the in-tree runtime (decision 0096 items 5, 6 and 16):
    # a chain of awaits, when_all, a task_scope with a throwing child, exec::when_all with a
    # cancel source, exception_ptrs held across a suspension, cancellation as a value; one
    # more image ends in its panic (a spawned task's escaping exception). Each links
    # throw-trace's capture: the chain case prints its exception's awaited frames (decision
    # 0107 item 3), which the offline symbolizer names from the ELF.
    set(coro_ex_source ${CMAKE_CURRENT_SOURCE_DIR}/tests/freestanding/coro_exceptions.cpp)
    # A VM image (uefi-common's runtime) prints the image line that places its frames; a
    # microcontroller runs its ELF where it was linked.
    set(coro_ex_image_line 1)
    if(VTR_MCU_IMAGES)
      set(coro_ex_image_line 0)
    endif()
    vtr_image(NAME coro_exceptions SOURCES ${coro_ex_source}
      DEPS ${VTR_PLATFORM} unwind cxxabi coro executor throw-trace)
    target_link_libraries(coro_exceptions PRIVATE vtr::throw-trace-capture)
    target_compile_definitions(coro_exceptions PRIVATE
      VTR_CORO_EXCEPTIONS_IMAGE_LINE=${coro_ex_image_line})
    # Each awaited frame by its coroutine, from its destroy function or, with
    # VTR_ASYNC_FRAMES, its await's site (the parameters DWARF gives differ by target).
    set(coro_chain_names
      "#0 0x[0-9a-f]+ \\(awaited\\) +\\(anonymous namespace\\)::chain\\("
      "#8 0x[0-9a-f]+ \\(awaited\\) +\\(anonymous namespace\\)::chain\\("
      "#9 0x[0-9a-f]+ \\(awaited\\) +\\(anonymous namespace\\)::chain_top\\("
      "#10 0x[0-9a-f]+ \\(awaited\\) +vtr::detail::run_detached\\(")
    vtr_qemu_test(NAME coro_exceptions_qemu IMAGE coro_exceptions TIMEOUT 60
      EXPECT "coro chain ok" "coro chain trace ok: 11 awaited frames" "coro when_all ok"
             "coro scope ok" "coro join ok" "coro held ok" "coro cancel ok" "coro parameter ok"
             "coro quiet ok" "coro exceptions ok"
      SYMBOLIZED ${coro_chain_names})
    set_property(TEST coro_exceptions_qemu APPEND PROPERTY LABELS "build-target:coro_exceptions")
    foreach(fatal IN ITEMS "detached|1|exception escaped the detached task image_worker \\(")
      string(REPLACE "|" ";" parts "${fatal}")
      list(GET parts 0 name)
      list(GET parts 1 number)
      list(GET parts 2 message)
      vtr_image(NAME coro_exceptions_${name} SOURCES ${coro_ex_source}
        DEPS ${VTR_PLATFORM} unwind cxxabi coro executor throw-trace)
      target_link_libraries(coro_exceptions_${name} PRIVATE vtr::throw-trace-capture)
      target_compile_definitions(coro_exceptions_${name} PRIVATE
        VTR_CORO_EXCEPTIONS_FATAL=${number} VTR_CORO_EXCEPTIONS_IMAGE_LINE=${coro_ex_image_line})
      # On the VM images the panic prints the image line and its frames, each with the name
      # the image's table gives it, read here with no tool, and which the offline symbolizer
      # names again from the ELF with files and lines (decision 0107 item 10).
      set(panic_names "")
      if(NOT VTR_MCU_IMAGES AND name STREQUAL "detached")
        set(panic_names
          "#0 0x[0-9a-f]+ vtr_panic_handler\\+0x[0-9a-f]+"
          "#[0-9]+ 0x[0-9a-f]+ \\(anonymous namespace\\)::spawns_failing\\(\\.\\.\\.\\)\\+0x[0-9a-f]+"
          SYMBOLIZED "#0 0x[0-9a-f]+ vtr_panic_handler\\+0x[0-9a-f]+ +vtr_panic_handler at "
          "0x[0-9a-f]+ +.*spawns_failing\\(vtr::exec::executor&\\).* at tests/freestanding/coro_exceptions.cpp:"
          "fatal_case\\(int\\)")
      endif()
      vtr_qemu_test(NAME coro_exceptions_${name}_qemu IMAGE coro_exceptions_${name} TIMEOUT 60
        ARGS --expect-status 35 EXPECT "coro chain ok" "coro scope ok" "coro held ok"
             "coro fatal: " "vtr panic: ${message}" ${panic_names})
      set_property(TEST coro_exceptions_${name}_qemu APPEND PROPERTY LABELS
        "build-target:coro_exceptions_${name}")
    endforeach()

    # throw_trace::print on a board's console (decision 0257), and what print_uncaught adds to
    # the panic of a detached task and of a noexcept function. A UEFI image names its frames,
    # with files and lines, a kernel image names them alone (its table holds no lines), and the
    # others print addresses.
    foreach(fatal detached terminate)
      set(number 1)
      set(panic "exception escaped the detached task night_shift")
      if(fatal STREQUAL "terminate")
        set(number 2)
        set(panic "std::terminate")
      endif()
      vtr_image(NAME throw_print_${fatal} SOURCES tests/freestanding/throw_print.cpp
        DEPS ${VTR_PLATFORM} unwind cxxabi core coro throw-trace)
      vtr_throw_trace(throw_print_${fatal})
      target_compile_definitions(throw_print_${fatal} PRIVATE VTR_THROW_PRINT_FATAL=${number})
      if(VTR_PLATFORM MATCHES "-uefi$")
        set(at_shelf "#[0-9] shop::read_shelf\\(\\) at throw_print.cpp:30")
        set(at_count "#[0-9] shop::count\\(...\\) at throw_print.cpp:38")
        set(waits "  task shop::night_shift\\(\\)")
      elseif(VTR_PLATFORM STREQUAL "aarch64-kernel")
        set(at_shelf "#[0-9] shop::read_shelf\\(\\)\\r?\\n")
        set(at_count "\\nint\\r?\\n  #0 shop::count\\(...\\)\\r?\\n")
        set(waits "  task shop::night_shift\\(\\)")
      else()
        set(at_shelf "#0 0x[0-9a-f]+")
        set(at_count "\\nint\\r?\\n(image: [^\\n]*\\n)?  #0 0x[0-9a-f]+")
        set(waits "#[0-9]+ 0x[0-9a-f]+ \\(awaited\\)")
      endif()
      # An exception caught in the task it is thrown in: with the full tier its trace names
      # the tasks that wait, the awaiting one with the line it waits at where the table has
      # lines (VTR_ASYNC_FRAMES, decision 0107 item 4).
      set(here "caught where thrown")
      if(VTR_ASYNC_FRAMES AND VTR_PLATFORM MATCHES "-uefi$")
        set(here "  #0 shop::count\\(...\\) at throw_print.cpp:38\\r?\\n  #1 shop::weigh\\(\\)"
          "  task shop::weigh\\(\\)\\r?\\n  task shop::morning\\(\\) at throw_print.cpp:56\\r?\\ncaught where thrown")
      elseif(VTR_ASYNC_FRAMES AND VTR_PLATFORM STREQUAL "aarch64-kernel")
        set(here "  task shop::weigh\\(\\)\\r?\\n  task shop::morning\\(\\)\\r?\\ncaught where thrown")
      endif()
      set(ends ${here} "terminate, with this exception:" "vtr panic: ${panic}")
      if(fatal STREQUAL "detached")
        list(APPEND ends "${waits}")
      else()
        list(APPEND ends "slots taken: 4")
      endif()
      vtr_qemu_test(NAME throw_print_${fatal}_qemu IMAGE throw_print_${fatal} TIMEOUT 60
        ARGS --expect-status 35
        EXPECT "shop::closed: no flour\\r?\\n    and no eggs" "caused by vtr::io_failure: "
          "${at_shelf}" "\\[shop::closed: no flour\\]\\r?\\n\\[    and no eggs\\]\\r?\\nlines taken: 2"
          "${at_count}" "  \\(no trace\\)" "no C\\+\\+ exception"
          "throw print ok" ${ends})
      set_property(TEST throw_print_${fatal}_qemu APPEND PROPERTY LABELS
        "build-target:throw_print_${fatal}")
    endforeach()

    # A cause's trace (decision 0107 item 8): two wraps by std::throw_with_nested, each
    # level's trace found through throw-trace's capture and printed.
    vtr_image(NAME throw_causes SOURCES tests/freestanding/throw_causes.cpp
      DEPS ${VTR_PLATFORM} unwind cxxabi core throw-trace)
    target_link_libraries(throw_causes PRIVATE vtr::throw-trace-capture)
    vtr_qemu_test(NAME throw_causes_qemu IMAGE throw_causes TIMEOUT 60
      EXPECT "causes: three traces" "causes: each named by its class"
             "causes: none left after the handler" "throw causes ok")
    set_property(TEST throw_causes_qemu APPEND PROPERTY LABELS "build-target:throw_causes")
    # Many exceptions held at once, a large one, and none of the image's memory left
    # (decision 0257 item 18), each with its trace.
    vtr_image(NAME throw_lifetime SOURCES tests/freestanding/throw_lifetime.cpp
      DEPS ${VTR_PLATFORM} unwind cxxabi core allocators throw-trace)
    target_link_libraries(throw_lifetime PRIVATE vtr::throw-trace-capture)
    vtr_qemu_test(NAME throw_lifetime_qemu IMAGE throw_lifetime TIMEOUT 60
      EXPECT "throw lifetime ok")
    set_property(TEST throw_lifetime_qemu APPEND PROPERTY LABELS "build-target:throw_lifetime")

    # <stdexcept> in an image (decision 0257 items 16 and 17).
    vtr_image(NAME std_errors SOURCES tests/freestanding/std_errors.cpp
      DEPS ${VTR_PLATFORM} cxxabi core allocators)
    vtr_qemu_test(NAME std_errors_qemu IMAGE std_errors TIMEOUT 60 EXPECT "std errors ok")
    set_property(TEST std_errors_qemu APPEND PROPERTY LABELS "build-target:std_errors")

    # web's matcher, whose searches in an image are not a hosted program's.
    vtr_image(NAME web_match SOURCES tests/freestanding/web_match.cpp DEPS ${VTR_PLATFORM} web)
    vtr_qemu_test(NAME web_match_qemu IMAGE web_match TIMEOUT 60 EXPECT "web match ok")
    set_property(TEST web_match_qemu APPEND PROPERTY LABELS "build-target:web_match")

    # http's handler boundary on the in-tree runtime (decision 0096 items 19 and 21):
    # throws across the handler's co_await answered 500 or aborted, on several
    # connections at once. Not on the constrained profiles,
    # which have no network (and no memchr for http's parser).
    if(NOT VTR_PLATFORM MATCHES "^(mps2-an505|riscv32-virt)$")
      vtr_image(NAME http_exceptions SOURCES tests/freestanding/http_exceptions.cpp
        DEPS ${VTR_PLATFORM} unwind cxxabi coro executor http pools async-io)
      vtr_qemu_test(NAME http_exceptions_qemu IMAGE http_exceptions TIMEOUT 60
        EXPECT "http early ok" "http late ok" "http buffered ok" "http exceptions ok")
      set_property(TEST http_exceptions_qemu APPEND PROPERTY LABELS
        "build-target:http_exceptions")
    endif()
  endif()
endif()

# The examples are networked compositions; the constrained profiles have no network.
if(VTR_BUILD_EXAMPLES AND NOT VTR_PLATFORM MATCHES "^(mps2-an505|riscv32-virt|aarch64-kernel)$")
  add_subdirectory(examples/web-app "${CMAKE_BINARY_DIR}/vtr/web-app")
  add_subdirectory(examples/hello-web "${CMAKE_BINARY_DIR}/vtr/hello-web")
  # hello-web's pay-for-use gates on a table with no option (tests/README.md).
  add_subdirectory(tests/hello-minimal "${CMAKE_BINARY_DIR}/vtr/hello-minimal")
  add_subdirectory(examples/hosted-http-client "${CMAKE_BINARY_DIR}/vtr/hosted-http-client")
  add_subdirectory(examples/https "${CMAKE_BINARY_DIR}/vtr/https")
  add_subdirectory(examples/reverse-proxy "${CMAKE_BINARY_DIR}/vtr/reverse-proxy")
  add_subdirectory(examples/sntp-tool "${CMAKE_BINARY_DIR}/vtr/sntp-tool")
  add_subdirectory(examples/fridge "${CMAKE_BINARY_DIR}/vtr/fridge")
  add_subdirectory(examples/clipboard "${CMAKE_BINARY_DIR}/vtr/clipboard")
  add_subdirectory(examples/plant-pot "${CMAKE_BINARY_DIR}/vtr/plant-pot")
  add_subdirectory(examples/every-core "${CMAKE_BINARY_DIR}/vtr/every-core")
  add_subdirectory(examples/multicore-http "${CMAKE_BINARY_DIR}/vtr/multicore-http")
  add_subdirectory(examples/multiqueue-echo "${CMAKE_BINARY_DIR}/vtr/multiqueue-echo")
  add_subdirectory(examples/multiqueue-http "${CMAKE_BINARY_DIR}/vtr/multiqueue-http")
  add_subdirectory(examples/storage-demo "${CMAKE_BINARY_DIR}/vtr/storage-demo")
elseif(VTR_BUILD_EXAMPLES AND VTR_PLATFORM STREQUAL "aarch64-kernel")
  # The kernel-image profile has one networked composition: the M1 app on the GEM.
  add_subdirectory(examples/web-app "${CMAKE_BINARY_DIR}/vtr/web-app")
endif()

# Cross-library tests (tests/README.md).
if(VTR_BUILD_EXAMPLES AND NOT VTR_FREESTANDING)
  add_subdirectory(examples/contour-wav "${CMAKE_BINARY_DIR}/vtr/contour-wav")
  add_subdirectory(examples/theme-studio "${CMAKE_BINARY_DIR}/vtr/theme-studio")
  add_subdirectory(examples/website "${CMAKE_BINARY_DIR}/vtr/website")
endif()
if(NOT VTR_FREESTANDING)
  add_subdirectory(tests/consumer)
  add_subdirectory(tests/wasm)
  add_subdirectory(benchmarks/suite/load "${CMAKE_BINARY_DIR}/vtr/load")
endif()
if(NOT VTR_FREESTANDING OR VTR_PLATFORM STREQUAL "x86_64-uefi")
  add_subdirectory(benchmarks/suite/servers/vtr "${CMAKE_BINARY_DIR}/vtr/shop")
endif()
vtr_test(NAME contour_model_test SOURCES tests/audio-model/contour_model_test.cpp DEPS contour wav audio-meter audio-transition)
if(TARGET contour_model_test)
  # C allocation is counted through these wrappers in every build; C++ allocation under
  # TSan through the sanitizer's hooks (the source says why).
  target_link_options(contour_model_test PRIVATE
    -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=aligned_alloc,--wrap=posix_memalign,--wrap=free)
  add_test(NAME audio_artifact_calibration COMMAND ${Python3_EXECUTABLE} -m unittest discover
    -s ${VTR_ROOT}/tools/audio-artifacts -p "test_*.py")
  set_tests_properties(audio_artifact_calibration PROPERTIES TIMEOUT 60 LABELS "tools;build-target:contour_model_test")
endif()
vtr_test(NAME fat_exfat_format_test SOURCES tests/interoperability/fat_exfat_format.cpp
  DEPS fat exfat block)
vtr_test(NAME whose_disk_test SOURCES tests/interoperability/whose_disk.cpp
  DEPS partition fat exfat block)
vtr_test(NAME tcp_differential_test SOURCES tests/interoperability/tcp_differential.cpp
  DEPS netstack executor simulation)
if(TARGET tcp_differential_test)
  # Linux's TCP is reached through vtrtap0 in a network namespace.
  set_tests_properties(tcp_differential_test PROPERTIES DISABLED TRUE)
  add_test(NAME tcp_differential_netns COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/netns/run_in_netns.py --tap vtrtap0 --addr 10.0.0.1/24
    --addr6 fd00::1/64 -- ${CMAKE_CROSSCOMPILING_EMULATOR}
    $<TARGET_FILE:tcp_differential_test>)
  set_tests_properties(tcp_differential_netns PROPERTIES
    LABELS "netns;build-target:tcp_differential_test" TIMEOUT 300)
endif()
vtr_test(NAME tcp_with_linux_test SOURCES tests/interoperability/tcp_with_linux.cpp
  DEPS netstack executor uring)
if(TARGET tcp_with_linux_test AND VTR_URING_RUNS)
  set_tests_properties(tcp_with_linux_test PROPERTIES DISABLED TRUE)
  add_test(NAME tcp_with_linux_netns COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/netns/run_in_netns.py --tap vtrtap0 --addr 10.0.0.1/24
    -- $<TARGET_FILE:tcp_with_linux_test>)
  set_tests_properties(tcp_with_linux_netns PROPERTIES
    LABELS "netns;build-target:tcp_with_linux_test" TIMEOUT 120)
endif()
# http's handler boundary (decision 0096 item 19) on the native stack over the simulator
# and on io_uring sockets: a 500 before the head, a TCP reset after it.
vtr_test(NAME http_failure_integration_test SOURCES tests/integration/http_failure_test.cpp
  DEPS http netstack executor simulation uring)
# http's accept loop on io_uring sockets with no descriptor free (EMFILE): it waits for a
# connection's end (io::accept_gate), then serves the one waiting in the backlog.
vtr_test(NAME http_accept_integration_test SOURCES tests/integration/http_accept_test.cpp
  DEPS http executor uring)
