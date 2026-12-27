# vtr in a program of someone else's (tests/README.md): each directory here is a project
# outside this build, which run.py copies away, configures, builds and runs. A sanitizer's
# preset and a cross build add nothing to what a consumer sees, but for Windows, which has
# libraries of its own.
if(VTR_BUILD_TESTS AND WIN32)
  add_test(NAME consumer_every_library COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/run.py every_library --cxx ${CMAKE_CXX_COMPILER}
    --toolchain ${VTR_ROOT}/cmake/toolchains/windows-x86_64.cmake)
  set_tests_properties(consumer_every_library PROPERTIES TIMEOUT 60 LABELS "build-nothing")
endif()
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND NOT CMAKE_CROSSCOMPILING)
  foreach(way first include subdirectories package own_pages traced every_library)
    add_test(NAME consumer_${way} COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/run.py
      ${way} --cxx ${CMAKE_CXX_COMPILER})
    set_tests_properties(consumer_${way} PROPERTIES TIMEOUT 60 LABELS "build-nothing")
  endforeach()
  # 22 s from ccache; with a header that is new, which is when a gate runs it, GCC took 84 s
  # beside other work.
  set_tests_properties(consumer_every_library PROPERTIES TIMEOUT 240)
endif()
