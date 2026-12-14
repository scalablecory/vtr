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

if(VTR_FREESTANDING AND TARGET hello_web AND VTR_BUILD_TESTS)
  # The image in a network namespace: dnsmasq's lease and DNS, the routes, /now's 200
  # through the lease's DNS server, 502 and 504; the boot time is printed.
  add_test(NAME hello_web_qemu COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_qemu_test.py
    $<TARGET_FILE_DIR:hello_web>/hello_web.img --arch ${VTR_UEFI_ARCH})
  set_tests_properties(hello_web_qemu PROPERTIES
    LABELS "netns;qemu;build-target:hello_web" TIMEOUT 120)
  # tools/run.py's serve mode on this application (QEMU's user-mode network).
  if(VTR_UEFI_ARCH STREQUAL "x86_64")
    add_test(NAME hello_web_serve_uefi COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/tests/run_serve.py --app hello-web --expect "Hello from vtr!"
      --host uefi-x86_64 --build-dir ${CMAKE_BINARY_DIR})
    set_tests_properties(hello_web_serve_uefi PROPERTIES
      LABELS "qemu;build-target:hello_web" TIMEOUT 60)
  endif()
endif()
