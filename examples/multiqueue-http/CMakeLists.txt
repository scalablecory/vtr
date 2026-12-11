# Per-core stacks with flow steering over multiqueue virtio-net (phase 9; decisions 0029
# and 0037): every core runs its own net::stack on its own queue pair, all with one
# address, and frames a core does not own go to their owner's inbox. The bootable image
# is the platform's (x86_64-uefi or aarch64-uefi); the simulated twin runs the same
# per-core code (mq_http.hpp) in ctest.
vtr_test(NAME mq_http_sim SOURCES sim.cpp LABELS "sim"
  DEPS http netstack simulation executor pools random sync)
if(TARGET mq_http_sim)
  target_include_directories(mq_http_sim PRIVATE ${VTR_ROOT}/libraries/net/netstack/tests)
endif()
if(VTR_FREESTANDING)
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  vtr_uefi_image(NAME mq_http_uefi SOURCES uefi.cpp
    DEPS ${VTR_PLATFORM} virtio executor pools pci netstack http sync random)
  # Several cores: not in a single-core build (kvm-x86_64-1core, VTR_MAX_CORES 1).
  if(VTR_BUILD_TESTS AND NOT VTR_MAX_CORES EQUAL 1)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME mq_http_uefi COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/mq_http_test.py
      $<TARGET_FILE_DIR:mq_http_uefi>/mq_http_uefi.img --arch ${VTR_UEFI_ARCH} --cores 4)
    set_tests_properties(mq_http_uefi PROPERTIES LABELS "netns;qemu" TIMEOUT 300)
    # More queue pairs than cores: the image enables only the pairs its cores start, or
    # the host's flows on the others are lost (review P9D-1).
    add_test(NAME mq_http_uefi_more_pairs COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/mq_http_test.py
      $<TARGET_FILE_DIR:mq_http_uefi>/mq_http_uefi.img --arch ${VTR_UEFI_ARCH} --cores 2 --queues 4)
    set_tests_properties(mq_http_uefi_more_pairs PROPERTIES LABELS "netns;qemu" TIMEOUT 300)
  endif()
endif()
