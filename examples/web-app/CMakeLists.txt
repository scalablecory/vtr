# The M1 web application: one app source (app.hpp), three composition roots.
if(NOT VTR_FREESTANDING)
  vtr_example(NAME web_app_linux SOURCES linux_sockets.cpp DEPS http mdns uring executor telemetry pools)
  vtr_example(NAME web_app_tap SOURCES linux_tap.cpp
    DEPS http mdns dhcp netstack uring executor telemetry pools)
  if(TARGET web_app_linux AND VTR_BUILD_TESTS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME m1_linux_sockets COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      linux-sockets $<TARGET_FILE:web_app_linux>)
    add_test(NAME m1_linux_tap COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      linux-tap $<TARGET_FILE:web_app_tap>)
    set_tests_properties(m1_linux_sockets m1_linux_tap PROPERTIES LABELS "netns;m1" TIMEOUT 120)
  endif()
endif()
