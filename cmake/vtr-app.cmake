# vtr_app(NAME n SOURCES ... [DEPS ...])
# An application on a web host (platforms/web-host/README.md): the SOURCES, which include
# <vtr/web/app.hpp> and define vtr::platform::app_main(), built for the preset in use.
# - A hosted preset: the Linux process `n` on io_uring (the host's main parses --port),
#   and the static library `n_sim`, the same SOURCES on the simulated host, which a twin
#   test links.
# - x86_64-uefi or aarch64-uefi (kvm-x86_64, qemu-aarch64): the UEFI image `n` (n.elf,
#   n.efi and the ESP n.img), virtio-net, DHCP and the console.
# - Any other platform: nothing (it has no web host).
# DEPS are the components the SOURCES use beyond web and the host's.
function(vtr_app)
  cmake_parse_arguments(A "" "NAME" "SOURCES;DEPS" ${ARGN})
  set(host ${VTR_ROOT}/platforms/web-host)
  if(NOT VTR_FREESTANDING)
    if(NOT VTR_BUILD_EXAMPLES)
      return()
    endif()
    vtr_example(NAME ${A_NAME} SOURCES ${A_SOURCES} ${host}/linux/src/main.cpp
      DEPS web http dns uring executor pools random random-linux ${A_DEPS})
    target_include_directories(${A_NAME} PRIVATE ${host}/linux/include ${host}/common/include)
    set(deps "")
    foreach(d IN ITEMS web http dns netstack executor pools simulation ${A_DEPS})
      vtr_require(${d})
      vtr_target_name(${d} dt)
      list(APPEND deps ${dt})
    endforeach()
    add_library(${A_NAME}_sim STATIC ${A_SOURCES})
    target_link_libraries(${A_NAME}_sim PUBLIC ${deps})
    target_include_directories(${A_NAME}_sim PUBLIC ${host}/sim/include ${host}/common/include)
    _vtr_link_common(${A_NAME}_sim)
  elseif(VTR_PLATFORM MATCHES "^(x86_64|aarch64)-uefi$")
    include(${VTR_ROOT}/cmake/vtr-native.cmake)
    vtr_uefi_image(NAME ${A_NAME} SOURCES ${A_SOURCES} ${host}/uefi/src/host.cpp
      DEPS ${VTR_PLATFORM} web http dns dhcp netstack virtio pci executor pools random
      ${A_DEPS})
    target_include_directories(${A_NAME} PRIVATE ${host}/uefi/include ${host}/common/include)
  endif()
endfunction()
