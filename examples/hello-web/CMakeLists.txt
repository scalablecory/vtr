# hello-web: the one-screen REST hello world (hello.cpp) on every web host
# (platforms/web-host): a Linux process on io_uring, a UEFI image, and its simulated twin.
include(${VTR_ROOT}/cmake/vtr-app.cmake)
vtr_app(NAME hello_web SOURCES hello.cpp)

if(TARGET hello_web_sim)
  # The twin: hello.cpp on the simulated host, with DNS, an upstream and link faults.
  vtr_test(NAME hello_web_twin SOURCES sim/twin_test.cpp LABELS "sim"
    DEPS web dns netstack simulation executor pools)
  if(TARGET hello_web_twin)
    target_link_libraries(hello_web_twin PRIVATE hello_web_sim)
  endif()
endif()
