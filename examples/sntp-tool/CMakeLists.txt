# SNTP query and serve on io_uring (phase 7), and its interoperability test against chrony
# in a network namespace (both directions).
vtr_example(NAME sntp_tool SOURCES sntp_tool.cpp DEPS ntp uring executor random-linux)
if(TARGET sntp_tool AND VTR_BUILD_TESTS)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME ntp_interop_chrony COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/interop_test.py $<TARGET_FILE:sntp_tool>)
  set_tests_properties(ntp_interop_chrony PROPERTIES LABELS "netns;interop" TIMEOUT 120
    SKIP_RETURN_CODE 77)
  # ntpsec, fetched without root by tools/interop/fetch-ntpsec.sh (both directions).
  add_test(NAME ntp_interop_ntpsec COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/interop_ntpsec_test.py $<TARGET_FILE:sntp_tool>)
  set_tests_properties(ntp_interop_ntpsec PROPERTIES LABELS "netns;interop" TIMEOUT 120
    SKIP_RETURN_CODE 77)
endif()
