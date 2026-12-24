# vtr in a program of someone else's (tests/README.md): each directory here is a project
# outside this build, which run.py copies away, configures, builds and runs. A sanitizer's
# preset and a cross build add nothing to what a consumer sees.
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND NOT CMAKE_CROSSCOMPILING)
  foreach(way include subdirectories package own_pages every_library)
    add_test(NAME consumer_${way} COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/run.py
      ${way} --cxx ${CMAKE_CXX_COMPILER})
    set_tests_properties(consumer_${way} PROPERTIES TIMEOUT 60 LABELS "build-nothing")
  endforeach()
endif()
