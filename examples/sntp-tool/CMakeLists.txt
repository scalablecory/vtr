# SNTP query and serve on io_uring (phase 7), and its interoperability test against chrony
# in a network namespace (both directions).
vtr_example(NAME sntp_tool SOURCES sntp_tool.cpp DEPS ntp dns uring executor random-linux)
# The simulated twin (C-I1): the same query and server (sntp_app.hpp) on two native-stack
# hosts in the simulator, fixed seeds, asymmetric paths, a stepped clock, link faults.
vtr_test(NAME sntp_sim SOURCES sim.cpp LABELS "sim"
  DEPS ntp dns netstack simulation executor pools random)
if(TARGET sntp_sim)
  target_include_directories(sntp_sim PRIVATE ${VTR_ROOT}/libraries/net/netstack/tests)
endif()
# Not under qemu-user, which has no io_uring (VTR_URING_RUNS).
if(TARGET sntp_tool AND VTR_BUILD_TESTS AND VTR_URING_RUNS)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME ntp_interop_chrony COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/interop_test.py $<TARGET_FILE:sntp_tool>)
  set_tests_properties(ntp_interop_chrony PROPERTIES LABELS "netns;interop" TIMEOUT 120
    SKIP_RETURN_CODE 77)
  # The full client (sync) and interleaved mode against chronyd as a server, and the
  # comparison with chronyd tracking the same server at the same time (decision 0056).
  add_test(NAME ntp_full_interop_chrony_server COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/full_interop_test.py $<TARGET_FILE:sntp_tool> server)
  set_tests_properties(ntp_full_interop_chrony_server PROPERTIES LABELS "netns;interop"
    TIMEOUT 120 SKIP_RETURN_CODE 77)
  # A comparison chronyd does not converge on is run again, up to three times. It measures
  # accuracy in real time, with receive stamps read in user space: it runs on optimized
  # and debug builds, not under the sanitizers (VTR_TEST_TIME_SCALE > 1), whose slowdown
  # it would measure instead (2026-12-13, linux-asan at load 18: chronyd void three times
  # in 150 s, then ours 3.9 ppm off). The client's memory safety under ASan is
  # ntp_full_test's (the same algorithms, deterministic) and the server part's above.
  if(VTR_TEST_TIME_SCALE EQUAL 1)
    add_test(NAME ntp_full_interop_chrony COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/full_interop_test.py $<TARGET_FILE:sntp_tool> comparison)
    # Labelled quiet: the test tiers leave it out (tools/ci/run.py). On linux-gcc at load
    # 14 to 17 ours ended 2.1 ppm off while chronyd, stamping in the kernel, settled in
    # 8 s (2026-12-13): run it alone, `ctest -L quiet`, on a quiet host (phase 13).
    set_tests_properties(ntp_full_interop_chrony PROPERTIES LABELS "netns;interop;quiet"
      TIMEOUT 300 SKIP_RETURN_CODE 77)
  endif()
  # ntpsec, fetched without root by tools/interop/fetch-ntpsec.sh (both directions).
  add_test(NAME ntp_interop_ntpsec COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/interop_ntpsec_test.py $<TARGET_FILE:sntp_tool>)
  set_tests_properties(ntp_interop_ntpsec PROPERTIES LABELS "netns;interop" TIMEOUT 120
    SKIP_RETURN_CODE 77)
endif()
