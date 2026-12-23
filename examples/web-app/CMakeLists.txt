# The M1 web application: one app source (app.hpp), several composition roots: Linux
# sockets, Linux TAP, the UEFI images (virtio-net on the UEFI web host, and the Intel
# NICs), the GEM kernel image and the simulated twins (sim/). The Raspberry Pi images
# (rpi.cpp) are defined in platforms/rpi-3b and platforms/rpi-zero-2w; README.md lists
# every entry file and image. Each file under cmake/ defines one service's or board's
# builds, tests and footprint gates on every preset, so items that change one do not
# meet in this file.
if(VTR_FREESTANDING)
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
endif()
# The web hosts' shared headers (app.hpp's bulk services and options), for every build here.
include_directories(${VTR_ROOT}/platforms/web-host/common/include)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/common.cmake)  # deps, symbol lists, twin helpers
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/kernel.cmake)  # the GEM kernel image, m1_sim_gem
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/hyperv.cmake)  # m1_sim_hyperv, the Hyper-V twin
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/uefi.cmake)   # the virtio-net UEFI images
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/intel.cmake)   # the Intel NIC images, their twins
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/tls.cmake)     # the TLS images and processes
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/linux.cmake)   # Linux sockets and TAP
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/twins.cmake)   # m1_sim(_https), the Pi twins
