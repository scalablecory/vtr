# vtr_app(NAME n SOURCES ... [DEPS ...] [HOSTS ...] [TRACES] [EVENT_LOG] [DISPLAY])
# An application on a web host (platforms/web-host/README.md): the SOURCES, which include
# <vtr/web/app.hpp> and define vtr::platform::app_main(), built for the preset in use.
# - A hosted preset: the Linux process `n` on io_uring (the host's main parses --port),
#   and the static library `n_sim`, the same SOURCES on the simulated host, which a twin
#   test links.
# - x86_64-uefi or aarch64-uefi (kvm-x86_64, qemu-aarch64): the UEFI image `n` (n.elf,
#   n.efi and the ESP n.img), virtio-net, DHCP and the console (vtr_app_uefi).
# - Any other platform: nothing (it has no web host).
# DEPS are the components the SOURCES use beyond web and the host's. HOSTS (default: linux
# sim uefi) limits the builds to those hosts, for SOURCES that ask for a host option a host
# does not serve, or that test one host alone. TRACES, for
# SOURCES that pass web::error_page (decision 0105): every build (the Linux process, `n_sim`
# and so its twin, the image) links throw-trace's capture (vtr::throw-trace-capture: the
# runtime's throw wrapped in an image, interposed on Linux, decision 0107 item 7; without
# it the page's link fails), the Linux process gets its function-name table appended
# after the link (vtr_trace_names, classed by the SOURCES), and it is linked with its
# symbols exported (-rdynamic), so the page's trace names the program's own functions
# (web_host::hosted_symbols: the table first, the exported symbols for the rest); a twin
# test that shows them sets ENABLE_EXPORTS on its executable and calls vtr_trace_names.
# After the names come the place of each call in the SOURCES and, unless the page is
# web::error_page_without_source, the text of its line.
# Without it the program has none of the capture, no table and exports nothing of its own.
# EVENT_LOG, for SOURCES that include <vtr/web/log.hpp> (decision 0108 item 25):
# each build gets the event log's components (log and sync, the live log's feed; log-linux on
# Linux; text-grid on UEFI),
# which only an application passing web::event_log links code of; the image is compiled with
# VTR_WEB_HOST_EVENT_LOG, which gives its web::fetcher the event log's hook (an image without
# EVENT_LOG has the hookless one: uefi_routes.hpp). DISPLAY, for one that
# passes it: the UEFI image links the display's entry (vtr::platform-display, which finds
# the firmware's framebuffer before boot services end); an image without it shows the log
# on the serial console alone. LINK_LOCAL, for SOURCES that include <vtr/web/link_local.hpp>
# (decision 0112): `n_sim` and the image get the link-local agent (linklocal); the Linux
# process gets nothing. (The image's DHCP host asks for broadcast replies because its option
# set has web::link_local: uefi_services.hpp's dhcp_host, no compile definition.)

# The machine component a hosted program's TLS asks for the CPU's AES instructions
# (platforms/web-host's crypto_features.hpp); empty where the crypto library has none. An
# image has its platform's.
set(vtr_web_host_cpu_deps "")
if(NOT VTR_FREESTANDING)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    set(vtr_web_host_cpu_deps x86_64)
  elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    set(vtr_web_host_cpu_deps aarch64)
  endif()
endif()

function(vtr_app)
  cmake_parse_arguments(A "TRACES;EVENT_LOG;DISPLAY;LINK_LOCAL" "NAME" "SOURCES;DEPS;HOSTS"
    ${ARGN})
  if(NOT A_HOSTS)
    set(A_HOSTS linux sim uefi)
  endif()
  set(host ${VTR_ROOT}/platforms/web-host)
  set(option_deps "") # the native hosts' (sim, UEFI) components for the flags' options
  if(A_EVENT_LOG)
    list(APPEND option_deps log sync) # sync: the live log's feed (header-only)
  endif()
  if(A_LINK_LOCAL)
    list(APPEND option_deps linklocal)
  endif()
  if(NOT VTR_FREESTANDING)
    if(NOT VTR_BUILD_EXAMPLES)
      return()
    endif()
    if("linux" IN_LIST A_HOSTS)
      set(linux_log_deps "")
      if(A_EVENT_LOG)
        set(linux_log_deps log log-linux sync)
      endif()
      # throw-trace-linux for hosted_symbols' header (its appended-table reader, header-only:
      # nothing of it links unless the error page names it).
      vtr_example(NAME ${A_NAME} SOURCES ${A_SOURCES} ${host}/linux/src/main.cpp
        DEPS web http dns uring executor pools random random-linux throw-trace-linux
        ${vtr_web_host_cpu_deps} ${linux_log_deps} ${A_DEPS})
      target_include_directories(${A_NAME} PRIVATE ${host}/linux/include ${host}/common/include)
      if(A_TRACES AND TARGET ${A_NAME})
        set_target_properties(${A_NAME} PROPERTIES ENABLE_EXPORTS ON)
        target_link_libraries(${A_NAME} PRIVATE vtr::throw-trace-capture)
        vtr_trace_names(TARGET ${A_NAME} APP_SOURCES ${A_SOURCES})
      endif()
    endif()
    if(NOT "sim" IN_LIST A_HOSTS)
      return()
    endif()
    set(deps "")
    foreach(d IN ITEMS web http dns netstack executor pools simulation throw-trace-linux
        ${vtr_web_host_cpu_deps} ${option_deps} ${A_DEPS})
      vtr_require(${d})
      vtr_target_name(${d} dt)
      list(APPEND deps ${dt})
    endforeach()
    add_library(${A_NAME}_sim STATIC ${A_SOURCES})
    target_link_libraries(${A_NAME}_sim PUBLIC ${deps})
    target_include_directories(${A_NAME}_sim PUBLIC ${host}/sim/include ${host}/common/include)
    _vtr_link_common(${A_NAME}_sim)
    if(A_TRACES)
      target_link_libraries(${A_NAME}_sim INTERFACE vtr::throw-trace-capture)
      # The SOURCES' debug information, which a twin's vtr_trace_names classes by.
      target_compile_options(${A_NAME}_sim PRIVATE -g)
    endif()
  elseif(VTR_PLATFORM MATCHES "^(x86_64|aarch64)-uefi$" AND "uefi" IN_LIST A_HOSTS)
    set(uefi_deps ${option_deps})
    if(A_EVENT_LOG)
      list(APPEND uefi_deps text-grid)
    endif()
    vtr_app_uefi(NAME ${A_NAME} SOURCES ${A_SOURCES} DEPS ${uefi_deps} ${A_DEPS})
    if(A_EVENT_LOG AND TARGET ${A_NAME})
      # The image's web::fetcher carries the event log's hook (uefi_routes.hpp); without
      # EVENT_LOG it is the hookless fetcher.
      target_compile_definitions(${A_NAME} PRIVATE VTR_WEB_HOST_EVENT_LOG)
    endif()
    if(A_TRACES AND TARGET ${A_NAME})
      target_link_libraries(${A_NAME} PRIVATE vtr::throw-trace-capture)
    endif()
    if(A_DISPLAY AND TARGET ${A_NAME})
      target_link_libraries(${A_NAME} PRIVATE vtr::platform-display)
    endif()
  endif()
endfunction()

# vtr_app_uefi(NAME n SOURCES ... [NIC virtio|e1000e|igb] [DEPS ...])
# The UEFI image `n` on the UEFI web host's machine, on x86_64-uefi or aarch64-uefi only:
# for an application that runs its own services on the machine
# (<vtr/web_host/uefi.hpp>, uefi_host::run_services; examples/web-app/uefi.cpp) as well as
# for vtr_app's. NIC (default virtio) is the driver the image links: the SOURCES pass the
# matching NIC type to run_services (virtio_nic, e1000e_nic or igb_nic; the Intel NICs on
# x86_64-uefi only). DEPS as vtr_app's.
function(vtr_app_uefi)
  cmake_parse_arguments(A "" "NAME;NIC" "SOURCES;DEPS" ${ARGN})
  if(NOT VTR_PLATFORM MATCHES "^(x86_64|aarch64)-uefi$")
    return()
  endif()
  set(host ${VTR_ROOT}/platforms/web-host)
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  if(NOT A_NIC OR A_NIC STREQUAL "virtio")
    set(nic_sources ${host}/uefi/src/virtio_nic.cpp)
    set(nic_deps virtio)
  elseif(A_NIC MATCHES "^(e1000e|igb)$" AND VTR_PLATFORM STREQUAL "x86_64-uefi")
    set(nic_sources "")
    set(nic_deps e1000 regs)
  else()
    message(FATAL_ERROR "vtr_app_uefi(${A_NAME}): no NIC ${A_NIC} on ${VTR_PLATFORM}")
  endif()
  vtr_uefi_image(NAME ${A_NAME} SOURCES ${A_SOURCES} ${host}/uefi/src/host.cpp ${nic_sources}
    APP_SOURCES ${A_SOURCES}
    SHORT_CRASH_TRACE
    DEPS ${VTR_PLATFORM} web http dns dhcp netstack ${nic_deps} pci executor pools random
    ${A_DEPS})
  target_include_directories(${A_NAME} PRIVATE ${host}/uefi/include ${host}/common/include)
endfunction()
