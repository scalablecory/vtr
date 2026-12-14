# The M1 web application: one app source (app.hpp), several composition roots: Linux
# sockets, Linux TAP, the UEFI images (virtio-net and the Intel NICs), the GEM kernel image
# and the simulated twin (sim/). The Raspberry Pi images (rpi.cpp) are defined in
# platforms/rpi-3b and platforms/rpi-zero-2w; README.md lists every entry file and image.
# The native-stack images are IPv4 with TCP: none of IPv6 is linked (decision 0043; review
# P9R-12). The list is netstack's (netstack_ipv6_linked shows its names match).
get_property(m1_ipv6_symbols GLOBAL PROPERTY VTR_NETSTACK_IPV6_SYMBOLS)
set(m1_forbid_ipv6 "")
foreach(s IN LISTS m1_ipv6_symbols)
  list(APPEND m1_forbid_ipv6 --forbid ${s})
endforeach()
# The plaintext builds link no TLS (M4 pay-for-use): no state machine, record layer, stream
# adapter, X.509, DRBG, cryptographic primitive (hashes, MACs, AEADs, key exchange,
# signatures: most of the TLS builds' code) or the HTTPS composition's budget and slots.
set(m1_forbid_tls --forbid "vtr::tls::" --forbid "vtr::x509::" --forbid "vtr::crypto::"
  --forbid "hmac_drbg" --forbid "https_server" --forbid "connection_budget")
# The TLS builds' positive control: the server side of TLS over the stream adapter, the
# certificate chain, the DRBG and the HTTPS composition; no TLS client.
set(m1_require_tls --require "vtr::tls::server<" --require "vtr::tls::stream_state<"
  --require "hmac_drbg" --require "web_app::https_server<" --require "vtr::http::"
  --forbid "vtr::tls::client<")
if(VTR_FREESTANDING AND VTR_PLATFORM STREQUAL "aarch64-kernel")
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  # The arm64 kernel image on a board with a Cadence GEM (kernel.cpp, decision 0066):
  # xlnx-zcu102 under QEMU, the GEM's PHY polled over MDIO, entropy from /chosen/rng-seed.
  set(kernel_app_deps aarch64-kernel http mdns dhcp netstack cadence phy regs telemetry
    executor pools)
  vtr_kernel_image(NAME web_app_kernel SOURCES kernel.cpp DEPS ${kernel_app_deps})
  vtr_kernel_image(NAME web_app_kernel_test SOURCES kernel.cpp DEPS ${kernel_app_deps})
  target_compile_definitions(web_app_kernel_test PRIVATE VTR_WEB_APP_TEST_SERVICES)
  if(VTR_BUILD_TESTS)
    # DHCP, mDNS, HTTP, ping and a link flap through the QEMU monitor, as m1_uefi, on
    # xlnx-zcu102 (TCG: slower than KVM, hence the longer timeout).
    add_test(NAME m1_kernel_zcu102 COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      kernel $<TARGET_FILE_DIR:web_app_kernel_test>/web_app_kernel_test.img
      --machine xlnx-zcu102 --dtb ${VTR_DTB_zcu102})
    add_test(NAME m1_kernel_zcu102_shipped COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      kernel $<TARGET_FILE_DIR:web_app_kernel>/web_app_kernel.img --shipped
      --machine xlnx-zcu102 --dtb ${VTR_DTB_zcu102})
    # Idle, as m1_uefi_idle: one timer wakeup between two counter dumps (the dump) and 30
    # PHY polls, which the run loop makes (gem_link.hpp), not the timers.
    add_test(NAME m1_kernel_zcu102_idle COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      kernel $<TARGET_FILE_DIR:web_app_kernel>/web_app_kernel.img --idle
      --machine xlnx-zcu102 --dtb ${VTR_DTB_zcu102})
    set_tests_properties(m1_kernel_zcu102 m1_kernel_zcu102_shipped m1_kernel_zcu102_idle
      PROPERTIES LABELS "netns;m1;qemu" TIMEOUT 300)
    # Pay-for-use: the GEM image carries the GEM and the clause 22 PHY driver, and none of
    # virtio, the Intel NICs, io_uring, storage, IPv6 or TLS.
    add_test(NAME m1_footprint_kernel COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_kernel>
      --forbid "vtr::virtio::" --forbid "vtr::e1000::" --forbid "vtr::uring::"
      --forbid "serve_bulk" --forbid "vtr::block::" --forbid "vtr::nvme::"
      --require "vtr::cadence::gem_device<" --require "vtr::phy::c22_phy<"
      --require "vtr::net::stack" --require "vtr::platform::" --require "stack::on_tcp"
      ${m1_forbid_ipv6} ${m1_forbid_tls})
    set_tests_properties(m1_footprint_kernel PROPERTIES LABELS "m1;footprint")
  endif()
elseif(VTR_FREESTANDING)
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  # The shipped image serves the greeting only; web_app_uefi_test adds the test services
  # (TCP discard and chargen, /stats) that the composition tests and measurements use.
  # The platform of the build tree's architecture (x86_64-uefi or aarch64-uefi): uefi.cpp
  # uses only the arch-neutral platform names.
  set(uefi_deps ${VTR_PLATFORM} http mdns dhcp netstack virtio telemetry executor pools pci)
  vtr_uefi_image(NAME web_app_uefi SOURCES uefi.cpp DEPS ${uefi_deps})
  vtr_uefi_image(NAME web_app_uefi_test SOURCES uefi.cpp DEPS ${uefi_deps})
  target_compile_definitions(web_app_uefi_test PRIVATE VTR_WEB_APP_TEST_SERVICES)
  # The TLS images (M4, https.hpp): HTTP on port 80 and HTTPS on 443, one connection budget.
  # Their credentials header is configuration with no default (uefi.cpp does not compile
  # without one). web_app_uefi_tls_test has the public test credentials and /stats; the
  # shipped web_app_uefi_tls has neither: it refuses the test credentials at compile time
  # (credentials_check.hpp, review M4R-7) and takes the header VTR_WEB_APP_TLS_CREDENTIALS
  # names, or, only when VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS asks for them, throwaway
  # credentials made for this build tree (fresh random keys, `web_app_credentials.py
  # --throwaway`) so CI builds and boots it. With neither, configuring fails
  # (credentials.cmake; review M4RR-4).
  vtr_uefi_image(NAME web_app_uefi_tls_test SOURCES uefi.cpp DEPS ${uefi_deps} tls tls-stream)
  target_compile_definitions(web_app_uefi_tls_test PRIVATE VTR_WEB_APP_TLS VTR_WEB_APP_TLS_TEST
    VTR_WEB_APP_TLS_CREDENTIALS="test_credentials.hpp")
  include(${CMAKE_CURRENT_SOURCE_DIR}/credentials.cmake)
  web_app_tls_credentials_choice(m1_tls_choice)
  set(m1_tls_ca "")
  if(m1_tls_choice STREQUAL "deployment")
    set(m1_tls_credentials ${VTR_WEB_APP_TLS_CREDENTIALS})
  else()
    set(m1_tls_credentials ${CMAKE_CURRENT_BINARY_DIR}/ci_credentials.hpp)
    set(m1_tls_ca ${CMAKE_CURRENT_BINARY_DIR}/ci_ca.pem)
    add_custom_command(OUTPUT ${m1_tls_credentials} ${m1_tls_ca}
      COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/crypto-vectors/web_app_credentials.py
        --throwaway ${m1_tls_credentials} ${m1_tls_ca}
      DEPENDS ${VTR_ROOT}/tools/crypto-vectors/web_app_credentials.py
      COMMENT "web-app: throwaway TLS credentials for the shipped TLS image")
  endif()
  vtr_uefi_image(NAME web_app_uefi_tls SOURCES uefi.cpp ${m1_tls_credentials}
    DEPS ${uefi_deps} tls tls-stream)
  target_compile_definitions(web_app_uefi_tls PRIVATE VTR_WEB_APP_TLS
    VTR_WEB_APP_TLS_CREDENTIALS="${m1_tls_credentials}")
  if(m1_tls_choice STREQUAL "throwaway") # asked for: credentials_check.hpp lets them through
    target_compile_definitions(web_app_uefi_tls PRIVATE VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS)
  endif()
  # The same app on the Intel NICs QEMU's q35 has (decision 0060): one image per NIC, chosen
  # at compile time, each holding its own driver alone.
  set(m1_intel_nics "")
  if(VTR_UEFI_ARCH STREQUAL "x86_64")
    set(m1_intel_nics e1000e igb)
  endif()
  foreach(nic IN LISTS m1_intel_nics)
    string(TOUPPER ${nic} nic_upper)
    set(nic_deps ${VTR_PLATFORM} http mdns dhcp netstack e1000 regs telemetry executor pools pci)
    vtr_uefi_image(NAME web_app_uefi_${nic} SOURCES uefi.cpp DEPS ${nic_deps})
    vtr_uefi_image(NAME web_app_uefi_${nic}_test SOURCES uefi.cpp DEPS ${nic_deps})
    target_compile_definitions(web_app_uefi_${nic} PRIVATE VTR_WEB_APP_NIC_${nic_upper})
    target_compile_definitions(web_app_uefi_${nic}_test PRIVATE VTR_WEB_APP_NIC_${nic_upper}
      VTR_WEB_APP_TEST_SERVICES)
  endforeach()
  if(VTR_BUILD_TESTS)
    foreach(nic IN LISTS m1_intel_nics)
      # DHCP, mDNS, HTTP, ping and a link flap through the QEMU monitor, as m1_uefi.
      add_test(NAME m1_uefi_${nic} COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
        uefi $<TARGET_FILE_DIR:web_app_uefi_${nic}_test>/web_app_uefi_${nic}_test.img
        --arch x86_64 --nic ${nic})
      add_test(NAME m1_uefi_${nic}_shipped COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
        uefi $<TARGET_FILE_DIR:web_app_uefi_${nic}>/web_app_uefi_${nic}.img --shipped
        --arch x86_64 --nic ${nic})
      set_tests_properties(m1_uefi_${nic} m1_uefi_${nic}_shipped PROPERTIES
        LABELS "netns;m1;qemu" TIMEOUT 240)
    endforeach()
    # Strict pay-for-use across NICs: each image carries its own driver and neither the
    # other chip nor virtio-net.
    if(m1_intel_nics)
      add_test(NAME m1_footprint_uefi_e1000e COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_uefi_e1000e>
        --forbid "vtr::virtio::" --forbid "igb_chip" --forbid "vtr::uring::"
        --forbid "serve_bulk" --forbid "vtr::block::"
        --require "e1000e_chip" --require "vtr::net::stack" --require "vtr::platform::"
        ${m1_forbid_ipv6} ${m1_forbid_tls})
      add_test(NAME m1_footprint_uefi_igb COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_uefi_igb>
        --forbid "vtr::virtio::" --forbid "e1000e_chip" --forbid "vtr::uring::"
        --forbid "serve_bulk" --forbid "vtr::block::"
        --require "igb_chip" --require "vtr::net::stack" --require "vtr::platform::"
        ${m1_forbid_ipv6} ${m1_forbid_tls})
      set_tests_properties(m1_footprint_uefi_e1000e m1_footprint_uefi_igb PROPERTIES
        LABELS "m1;footprint")
    endif()
    add_test(NAME m1_uefi COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      uefi $<TARGET_FILE_DIR:web_app_uefi_test>/web_app_uefi_test.img --arch ${VTR_UEFI_ARCH})
    set_tests_properties(m1_uefi PROPERTIES LABELS "netns;m1;qemu" TIMEOUT 180)
    # The shipped image boots, takes a lease and answers HTTP and mDNS, and serves no test
    # service.
    add_test(NAME m1_uefi_shipped COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      uefi $<TARGET_FILE_DIR:web_app_uefi>/web_app_uefi.img --shipped --arch ${VTR_UEFI_ARCH})
    set_tests_properties(m1_uefi_shipped PROPERTIES LABELS "netns;m1;qemu" TIMEOUT 180)
    # An idle image takes no timer wakeups beyond protocol timers and its 30 s counter dump.
    add_test(NAME m1_uefi_idle COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      uefi $<TARGET_FILE_DIR:web_app_uefi>/web_app_uefi.img --idle --arch ${VTR_UEFI_ARCH})
    set_tests_properties(m1_uefi_idle PROPERTIES LABELS "netns;m1;qemu" TIMEOUT 180)
    # tools/run.py's serve mode: the shipped image booted with a host port forwarded over
    # QEMU's user-mode network, GET / through it, then Ctrl-C stops the guest.
    if(VTR_UEFI_ARCH STREQUAL "x86_64")
      add_test(NAME run_serve_uefi COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/tests/run_serve.py --host uefi-x86_64 --build-dir ${CMAKE_BINARY_DIR})
      set_tests_properties(run_serve_uefi PROPERTIES
        LABELS "qemu;build-target:web_app_uefi" TIMEOUT 60)
    endif()
    # Interoperability and impairment (udhcpd, Avahi, wrk, Linux TCP options, tc netem).
    add_test(NAME interop_uefi COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py
      uefi $<TARGET_FILE_DIR:web_app_uefi_test>/web_app_uefi_test.img --arch ${VTR_UEFI_ARCH})
    # The impairment rows as their own tests, three each, so that each stays under a minute.
    foreach(half 1 2)
      add_test(NAME interop_uefi_netem_${half} COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py
        uefi $<TARGET_FILE_DIR:web_app_uefi_test>/web_app_uefi_test.img --netem-only ${half}
        --arch ${VTR_UEFI_ARCH})
    endforeach()
    set_tests_properties(interop_uefi interop_uefi_netem_1 interop_uefi_netem_2 PROPERTIES
      LABELS "netns;m1;qemu;interop" TIMEOUT 600)
    # M1 footprint gate: the bootable image carries no io_uring code and, as shipped, no
    # test service (the counters still go to the serial console every 30 s). Coroutine
    # frames choose their default-pool bucket at compile time: no out-of-line
    # buckets::index or frame operators, shared by every coroutine (review CA-10).
    add_test(NAME m1_footprint_uefi COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
      $<TARGET_FILE:web_app_uefi> --forbid "vtr::uring::" --forbid "io_uring"
      --forbid "buckets::index" --forbid "frame_allocation::operator"
      --forbid "frame_deallocate" --forbid "default_pool::deallocate[(]void"
      --forbid "format_http_date" --forbid "response_stream" --forbid "body_reader"
      --forbid "serve_bulk" --forbid "bulk_session"
      --forbid "spsc_ring" --forbid "mpsc_ring" --forbid "wake_flag" --forbid "pipelined_client"
      # Storage is not selected (decision 0051): no block, partition, FAT, exFAT, virtio-blk
      # or NVMe code.
      --forbid "vtr::block::" --forbid "vtr::partition::" --forbid "vtr::fat::"
      --forbid "vtr::exfat::" --forbid "blk_device" --forbid "vtr::nvme::"
      # The Intel NIC drivers are other images' (decision 0060).
      --forbid "vtr::e1000::"
      --require "vtr::virtio::" --require "vtr::net::stack" --require "vtr::platform::"
      --require "stack::on_tcp" ${m1_forbid_ipv6} ${m1_forbid_tls})
    add_test(NAME m1_footprint_uefi_test COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
      $<TARGET_FILE:web_app_uefi_test> --require "serve_bulk" ${m1_forbid_tls})
    # The TLS images (M4): TLS's server side and the DRBG, nothing of io_uring or storage.
    foreach(v "" "_test") # m1_footprint_uefi_tls (shipped) and m1_footprint_uefi_tls_test
      add_test(NAME m1_footprint_uefi_tls${v} COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_uefi_tls${v}>
        ${m1_require_tls} --forbid "vtr::uring::" --forbid "vtr::block::" --forbid "vtr::e1000::"
        --forbid "serve_bulk" --require "vtr::virtio::" --require "stack::on_tcp"
        ${m1_forbid_ipv6})
      set_tests_properties(m1_footprint_uefi_tls${v} PROPERTIES LABELS "m1;footprint")
    endforeach()
    set_tests_properties(m1_footprint_uefi m1_footprint_uefi_test PROPERTIES
      LABELS "m1;footprint")
    # M4: the TLS test image boots, takes a lease, answers mDNS, serves HTTP on 80 and HTTPS
    # on 443 to curl (TLS 1.3, the test root, a chain with an intermediate), both at once and
    # each under a flood of the other, with peers that vanish after the handshake, and again
    # after a link flap.
    add_test(NAME m1_uefi_https COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
      uefi $<TARGET_FILE_DIR:web_app_uefi_tls_test>/web_app_uefi_tls_test.img --https
      --arch ${VTR_UEFI_ARCH})
    set_tests_properties(m1_uefi_https PROPERTIES LABELS "netns;m1;qemu" TIMEOUT 300)
    # The shipped TLS image with the build tree's throwaway credentials: the same, and no
    # /stats on either port (review M4R-7).
    if(m1_tls_ca)
      add_test(NAME m1_uefi_https_shipped COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
        uefi $<TARGET_FILE_DIR:web_app_uefi_tls>/web_app_uefi_tls.img --https --shipped
        --ca ${m1_tls_ca} --arch ${VTR_UEFI_ARCH})
      set_tests_properties(m1_uefi_https_shipped PROPERTIES LABELS "netns;m1;qemu" TIMEOUT 300)
    endif()
    # A single-core build (kvm-x86_64-1core, review CA-4): atomics only in the interrupt
    # handoff, none in the allocators or the frame path. The image defines no interrupt
    # hook, so the stubs' `vtr_isr_route` is the weak alias at the dispatch's address
    # (hal/x86_64/include/vtr/x86_64/interrupt_hook.hpp), and the disassembly may name the
    # handoff's code by either symbol: `--alias` checks it is still the alias.
    if(VTR_MAX_CORES EQUAL 1)
      add_test(NAME m1_footprint_uefi_1core COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_uefi>
        --forbid "vtr_cpu_index" --forbid "alloc::concurrent"
        --alias vtr_isr_route=vtr_isr_dispatch
        --atomics-only-in "^vtr_isr_(dispatch|route)$" --atomics-only-in "interrupt_source::poll")
      set_tests_properties(m1_footprint_uefi_1core PROPERTIES LABELS "m1;footprint")
    endif()
  endif()
else()
  vtr_example(NAME web_app_linux SOURCES linux_sockets.cpp DEPS http mdns uring executor telemetry pools random-linux)
  # As for UEFI: web_app_tap ships without the test services, web_app_tap_test has them.
  set(tap_deps http mdns dhcp netstack uring executor telemetry pools random-linux)
  vtr_example(NAME web_app_tap SOURCES linux_tap.cpp DEPS ${tap_deps})
  vtr_example(NAME web_app_tap_test SOURCES linux_tap.cpp DEPS ${tap_deps})
  if(TARGET web_app_tap_test)
    target_compile_definitions(web_app_tap_test PRIVATE VTR_WEB_APP_TEST_SERVICES)
  endif()
  # The TLS builds (M4, https.hpp): HTTP on port 80 and HTTPS on 443 at once, one connection
  # budget. Separate targets: the builds above link no TLS (their footprint gates).
  vtr_example(NAME web_app_linux_tls SOURCES linux_sockets.cpp
    DEPS http mdns uring executor telemetry pools random-linux tls tls-stream)
  # As for the plaintext TAP builds: web_app_tap_tls ships without /stats,
  # web_app_tap_tls_test has it (review M4R-7).
  vtr_example(NAME web_app_tap_tls SOURCES linux_tap.cpp DEPS ${tap_deps} tls tls-stream)
  vtr_example(NAME web_app_tap_tls_test SOURCES linux_tap.cpp DEPS ${tap_deps} tls tls-stream)
  foreach(t web_app_linux_tls web_app_tap_tls web_app_tap_tls_test)
    if(TARGET ${t})
      target_compile_definitions(${t} PRIVATE VTR_WEB_APP_TLS)
    endif()
  endforeach()
  if(TARGET web_app_tap_tls_test)
    target_compile_definitions(web_app_tap_tls_test PRIVATE VTR_WEB_APP_TLS_TEST)
  endif()
  # A shipped build refuses the public test credentials at compile time (review M4R-7):
  # case 0 (a test build) compiles, case 1 (a shipped one) must not.
  if(VTR_BUILD_TESTS)
    # Cases 2 and 3 (review M4RR-4): throwaway credentials in a shipped build that did not
    # ask for them must not compile; with VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS they do.
    foreach(n 0 1 2 3)
      add_test(NAME m1_tls_credentials_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
        -fsyntax-only -DVTR_CASE=${n} ${CMAKE_CURRENT_SOURCE_DIR}/tests/credentials_refused.cpp)
      set_tests_properties(m1_tls_credentials_refused_${n} PROPERTIES LABELS "m1")
    endforeach()
    set_tests_properties(m1_tls_credentials_refused_1 m1_tls_credentials_refused_2 PROPERTIES
      WILL_FAIL TRUE)
    # Configuring the shipped TLS image without credentials fails (review M4RR-4): neither
    # variable set must fail, the throwaway option alone must not.
    add_test(NAME m1_tls_credentials_required COMMAND ${CMAKE_COMMAND}
      -P ${CMAKE_CURRENT_SOURCE_DIR}/credentials.cmake)
    add_test(NAME m1_tls_credentials_throwaway_asked COMMAND ${CMAKE_COMMAND}
      -DVTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS=ON -P ${CMAKE_CURRENT_SOURCE_DIR}/credentials.cmake)
    set_tests_properties(m1_tls_credentials_required m1_tls_credentials_throwaway_asked
      PROPERTIES LABELS "m1")
    set_tests_properties(m1_tls_credentials_required PROPERTIES
      PASS_REGULAR_EXPRESSION "CMake Error at [^\n]*credentials[.]cmake")
    set_tests_properties(m1_tls_credentials_throwaway_asked PROPERTIES
      PASS_REGULAR_EXPRESSION "web-app TLS credentials: throwaway")
  endif()
  # The twins' hand-written tests take vtr_test's time scale (vtr.cmake: three times under
  # ASan, twenty under an emulator); `seconds` is the plain build's limit.
  function(m1_sim_props test labels seconds)
    math(EXPR t "${seconds} * ${VTR_TEST_TIME_SCALE}")
    set_tests_properties(${test} PROPERTIES LABELS "${labels}" TIMEOUT ${t})
  endfunction()
  # The link fault matrix, one test per row after the first (the target's own test runs the
  # clean row): `binary`'s "<prefix> fault matrix: <row>" as test <binary>_<row>.
  function(m1_sim_fault_rows binary prefix seconds)
    foreach(row IN LISTS ARGN)
      string(REPLACE " " "_" n "${row}")
      add_test(NAME ${binary}_${n} COMMAND ${binary} "${prefix} fault matrix: ${row}")
      m1_sim_props(${binary}_${n} "m1;sim" ${seconds})
    endforeach()
  endfunction()
  # The simulated twin: the same app on the native stack and virtio driver over the
  # simulator (M1b item 4). m1_sim and m1_sim_<row> run the link fault matrix in every
  # preset; the seven-day run (m1_sim_week, label "long") takes about 12 s optimized and
  # minutes in debug and sanitizer builds, so CI runs it in the linux-clang stage
  # (tools/ci.sh).
  set(m1_fault_rows loss duplication corruption "vouched corruption" jitter "every fault")
  # The twin's sources (sim/twin.hpp): the peers, the scenarios and the long runs, with a
  # board's host (sim/board_*.cpp) and, but on the Pi boards, the app's environment
  # (sim/env.cpp); the TLS build's twin adds its own scenarios (sim/https.cpp).
  set(m1_sim_common sim/peers.cpp sim/scenarios.cpp sim/long_runs.cpp)
  set(m1_sim_sources ${m1_sim_common} sim/env.cpp sim/board_nic.cpp)
  # A board's twin runs what depends on its device path (README "The twins"): the fault
  # matrix (its rows given to m1_sim_fault_rows), /stats with the board's own groups, the
  # shortages of the resources its driver touches (ARGN: the TEST_CASE names' "<what>"), the
  # idle app's wakeups, and a long run with flaps (sim/long_runs.cpp; 60 virtual hours, 10
  # on the Pi boards). The scenarios that do not
  # (the app's own pools, the bulk services' timeouts and accept, a week) are the virtio
  # twin's.
  function(m1_sim_board binary)
    add_test(NAME ${binary}_stats COMMAND ${binary} "/stats")
    m1_sim_props(${binary}_stats "m1;sim" 60)
    add_test(NAME ${binary}_idle COMMAND ${binary} "an idle app wakes")
    m1_sim_props(${binary}_idle "m1;sim" 60)
    add_test(NAME ${binary}_long COMMAND ${binary} "a long run with renewals")
    m1_sim_props(${binary}_long "m1;sim" 90)
    foreach(r IN LISTS ARGN)
      string(REPLACE " " "_" n "${r}")
      string(TOLOWER "${n}" n)
      add_test(NAME ${binary}_exhausted_${n} COMMAND ${binary} "m1-sim exhausted: ${r}")
      m1_sim_props(${binary}_exhausted_${n} "m1;sim" 60)
    endforeach()
  endfunction()
  vtr_test(NAME m1_sim SOURCES ${m1_sim_sources} ARGS "m1-sim fault matrix: clean link" LABELS "m1;sim"
    DEPS http mdns dhcp netstack virtio executor simulation pools random telemetry TIMEOUT 120)
  if(TARGET m1_sim)
    target_include_directories(m1_sim PRIVATE ${VTR_ROOT}/libraries/net/netstack/tests
      ${VTR_ROOT}/hal/virtio/tests)
    m1_sim_fault_rows(m1_sim m1-sim 120 ${m1_fault_rows})
    # The scenarios' sizes fit the tiers (CLAUDE.md): alone, each takes 22 s at most on
    # linux-gcc and, at a smaller size (sim/host.hpp, `sanitized`), 44 s at most on linux-asan
    # (2026-12-13, load 4 to 5); beside the rest of the module at -j8 and load 15, up to
    # about a minute. The timeouts are two to three times that.
    add_test(NAME m1_sim_exhaustion COMMAND m1_sim "resource exhaustion")
    m1_sim_props(m1_sim_exhaustion "m1;sim" 150)
    # One test per resource (L5.16). Each filter names one TEST_CASE in sim/scenarios.cpp
    # ("m1-sim exhausted: <what> ...").
    foreach(r IN ITEMS "connection buffer" "response buffer" "mDNS buffer" "DHCP buffer"
                       "transmit buffer" "device receive" "receive swap" "reassembly pool"
                       "coroutine frame" "device transmit ring" "segmentation frame pool")
      string(REPLACE " " "_" n "${r}")
      string(TOLOWER "${n}" n)
      add_test(NAME m1_sim_exhausted_${n} COMMAND m1_sim "m1-sim exhausted: ${r}")
      m1_sim_props(m1_sim_exhausted_${n} "m1;sim" 120)
    endforeach()
    add_test(NAME m1_sim_accept COMMAND m1_sim "failing bulk accept")
    m1_sim_props(m1_sim_accept "m1;sim" 60)
    add_test(NAME m1_sim_bulk_idle COMMAND m1_sim "after the idle timeout")
    m1_sim_props(m1_sim_bulk_idle "m1;sim" 120)
    add_test(NAME m1_sim_stats COMMAND m1_sim "/stats")
    m1_sim_props(m1_sim_stats "m1;sim" 120)
    add_test(NAME m1_sim_week COMMAND m1_sim "seven virtual days")
    m1_sim_props(m1_sim_week "m1;sim;long" 1800)
    add_test(NAME m1_sim_idle COMMAND m1_sim "an idle app wakes")
    m1_sim_props(m1_sim_idle "m1;sim" 60)
  endif()
  # The TLS build's twin (M4): the same app serving HTTP on 80 and HTTPS on 443 under one
  # budget, 40 HTTPS clients beside the 1,000 plain ones through the link fault matrix (one
  # test per row); then a flood on each port in turn while the other's clients are served.
  vtr_test(NAME m1_sim_https SOURCES ${m1_sim_sources} sim/https.cpp ARGS "m1-sim https fault matrix: clean link"
    LABELS "m1;sim"
    DEPS http mdns dhcp netstack virtio executor simulation pools random telemetry tls tls-stream
    TIMEOUT 120)
  if(TARGET m1_sim_https)
    target_include_directories(m1_sim_https PRIVATE ${VTR_ROOT}/libraries/net/netstack/tests
      ${VTR_ROOT}/hal/virtio/tests)
    m1_sim_fault_rows(m1_sim_https "m1-sim https" 120 loss duplication corruption jitter
      "every fault")
    # A test build: the test credentials are allowed (credentials_check.hpp).
    target_compile_definitions(m1_sim_https PRIVATE VTR_WEB_APP_SIM_HTTPS VTR_WEB_APP_TLS
      VTR_WEB_APP_TLS_TEST)
    add_test(NAME m1_sim_https_budget COMMAND m1_sim_https "m1-sim https: a flood")
    m1_sim_props(m1_sim_https_budget "m1;sim" 120)
    # Review M4R-1: peers that vanish after the handshake on one port, more than the TCP
    # table holds, while the other port is served (decision 0064).
    add_test(NAME m1_sim_https_vanishing COMMAND m1_sim_https "m1-sim https: peers that vanish")
    m1_sim_props(m1_sim_https_vanishing "m1;sim" 120)
    # Review M4RR-1: 48 peers that read the server's flight slowly after it closes them
    # (decision 0065's drain limit).
    add_test(NAME m1_sim_https_slow_readers
             COMMAND m1_sim_https "m1-sim https: peers that read the server's flight slowly")
    m1_sim_props(m1_sim_https_slow_readers "m1;sim" 150)
    # The rest of the review's findings: a plain connection over the budget gets its 503
    # (M4R-2), the handshake deadline (M4R-5), DNS-SD and the key/leaf check (M4R-8), and
    # KeyUpdate clients that never read giving their HTTPS slots back (M4R-9).
    foreach(p "reject:a plain client over the budget" "deadline:a silent TLS connection"
              "dnssd:_https._tcp is advertised" "key:the key must match")
      string(REPLACE ":" ";" pair "${p}")
      list(GET pair 0 n)
      list(GET pair 1 f)
      add_test(NAME m1_sim_https_${n} COMMAND m1_sim_https "m1-sim https: ${f}")
      m1_sim_props(m1_sim_https_${n} "m1;sim" 60)
    endforeach()
    # 26,400 KeyUpdates (6,600 under ASan): the module's longest test.
    add_test(NAME m1_sim_https_keyupdate
             COMMAND m1_sim_https "m1-sim https: clients that request KeyUpdates")
    m1_sim_props(m1_sim_https_keyupdate "m1;sim" 180)
    # The resource-exhaustion matrix on the TLS twin (M4R-6), with its HTTPS checks: the
    # HTTPS clients served again after each shortage, TLS slots and budget back to their
    # quiet values.
    foreach(r IN ITEMS "connection buffer" "response buffer" "mDNS buffer" "DHCP buffer"
                       "transmit buffer" "device receive" "receive swap" "reassembly pool"
                       "coroutine frame" "device transmit ring" "segmentation frame pool")
      string(REPLACE " " "_" n "${r}")
      string(TOLOWER "${n}" n)
      add_test(NAME m1_sim_https_exhausted_${n} COMMAND m1_sim_https "m1-sim exhausted: ${r}")
      m1_sim_props(m1_sim_https_exhausted_${n} "m1;sim" 120)
    endforeach()
  endif()
  # The driver-path shortages: the transmit pool (the driver's transmit path), the receive
  # pools (the ring's refill) and the transmit ring (the device's).
  set(m1_board_shortages "transmit buffer" "receive swap" "device transmit ring")
  # The Intel images' twins (decision 0060): the same scenarios on the e1000 driver over its
  # register model.
  foreach(nic e1000e igb)
    string(TOUPPER ${nic} nic_upper)
    vtr_test(NAME m1_sim_${nic} SOURCES ${m1_sim_sources} ARGS "m1-sim fault matrix: clean link"
      LABELS "m1;sim"
      DEPS http mdns dhcp netstack e1000 executor simulation pools random telemetry TIMEOUT 120)
    if(TARGET m1_sim_${nic})
      target_include_directories(m1_sim_${nic} PRIVATE ${VTR_ROOT}/libraries/net/netstack/tests
        ${VTR_ROOT}/hal/e1000/tests)
      target_compile_definitions(m1_sim_${nic} PRIVATE VTR_WEB_APP_SIM_${nic_upper})
      m1_sim_fault_rows(m1_sim_${nic} m1-sim 120 ${m1_fault_rows})
      m1_sim_board(m1_sim_${nic} ${m1_board_shortages} "device receive")
    endif()
  endforeach()
  # The zcu102 kernel image's twin: the Cadence GEM driver over its register model, the
  # PHY driver over the model's PHY, and the image's link path (gem_link.hpp). No vouched
  # row: the GEM vouches for no checksum.
  vtr_test(NAME m1_sim_gem SOURCES ${m1_sim_common} sim/env.cpp sim/board_gem.cpp
    ARGS "m1-sim fault matrix: clean link" LABELS "m1;sim"
    DEPS http mdns dhcp netstack cadence phy executor simulation pools random telemetry
    TIMEOUT 120)
  if(TARGET m1_sim_gem)
    target_include_directories(m1_sim_gem PRIVATE ${VTR_ROOT}/libraries/net/netstack/tests
      ${VTR_ROOT}/hal/cadence/tests ${VTR_ROOT}/libraries/net/phy/tests)
    target_compile_definitions(m1_sim_gem PRIVATE VTR_WEB_APP_SIM_GEM)
    m1_sim_fault_rows(m1_sim_gem m1-sim 120 loss duplication corruption jitter "every fault")
    m1_sim_board(m1_sim_gem ${m1_board_shortages})
  endif()
  # The Raspberry Pi images' twins (platforms/rpi-3b, platforms/rpi-zero-2w): the image's
  # composition (rpi_app.hpp) over the DWC2 driver on its register model, the function
  # behind a simulated hub on the 3B and on the root port on the Zero 2 W. Built as the
  # test image is (the test services). The USB requests' pool joins the shortages. Each twin
  # also loses its function on the bus and gets it back (`_usb_loss`).
  # m1_sim_rpi_3b_lan is the 3B's LAN9514 build (web_app_rpi_3b_lan, not booted: QEMU has
  # no LAN95xx) over hal/lan95xx's function model on the hub's port 1; its model cannot hold
  # its bulk OUT endpoint, so no full transmit path there.
  foreach(board 3b zero_2w 3b_lan)
    set(t m1_sim_rpi_${board})
    set(defs VTR_WEB_APP_TEST_SERVICES)
    set(shortages "transmit buffer" "receive swap" "device transmit ring" "USB request pool")
    if(board STREQUAL "3b_lan")
      list(APPEND defs VTR_WEB_APP_BOARD_RPI_3B VTR_WEB_APP_NIC_LAN95XX)
      list(REMOVE_ITEM shortages "device transmit ring")
    else()
      string(TOUPPER ${board} board_upper)
      list(APPEND defs VTR_WEB_APP_BOARD_RPI_${board_upper})
    endif()
    vtr_test(NAME ${t} SOURCES ${m1_sim_common} sim/board_rpi.cpp sim/rpi.cpp
      ARGS "m1-sim fault matrix: clean link" LABELS "m1;sim" TIMEOUT 120
      DEPS http mdns dhcp netstack dwc2 usb lan95xx sdhci sd executor simulation pools random
      telemetry)
    if(TARGET ${t})
      target_include_directories(${t} PRIVATE ${VTR_ROOT}/libraries/net/netstack/tests
        ${VTR_ROOT}/hal/dwc2/tests ${VTR_ROOT}/hal/lan95xx/tests ${VTR_ROOT}/hal/sdhci/tests)
      target_compile_definitions(${t} PRIVATE ${defs})
      m1_sim_fault_rows(${t} m1-sim 120 loss duplication corruption jitter "every fault")
      m1_sim_board(${t} ${shortages})
      add_test(NAME ${t}_usb COMMAND ${t} "USB bring-up")
      m1_sim_props(${t}_usb "m1;sim" 60)
      add_test(NAME ${t}_usb_loss COMMAND ${t} "USB loss")
      m1_sim_props(${t}_usb_loss "m1;sim" 60)
      if(NOT board STREQUAL "zero_2w") # the 3B's SD card (rpi_sd.hpp), its slot empty
        add_test(NAME ${t}_no_card COMMAND ${t} "empty SD slot")
        m1_sim_props(${t}_no_card "m1;sim" 60)
      endif()
    endif()
  endforeach()
  if(TARGET web_app_linux AND VTR_BUILD_TESTS)
    # The run tests: not under qemu-user, which has no io_uring (VTR_URING_RUNS).
    if(VTR_URING_RUNS)
      add_test(NAME m1_linux_sockets COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
        linux-sockets $<TARGET_FILE:web_app_linux>)
      add_test(NAME m1_linux_tap COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
        linux-tap $<TARGET_FILE:web_app_tap_test>)
      add_test(NAME m1_linux_tap_shipped COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py
        linux-tap $<TARGET_FILE:web_app_tap> --shipped)
      set_tests_properties(m1_linux_sockets m1_linux_tap m1_linux_tap_shipped PROPERTIES
        LABELS "netns;m1" TIMEOUT 120)
      add_test(NAME interop_linux_sockets COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py linux-sockets $<TARGET_FILE:web_app_linux>)
      add_test(NAME interop_linux_tap COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py linux-tap $<TARGET_FILE:web_app_tap_test>)
      # The impairment rows as their own tests, three each, so that each stays under a
      # minute.
      foreach(half 1 2)
        add_test(NAME interop_linux_tap_netem_${half} COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py linux-tap $<TARGET_FILE:web_app_tap_test>
          --netem-only ${half})
      endforeach()
      set_tests_properties(interop_linux_sockets interop_linux_tap interop_linux_tap_netem_1
        interop_linux_tap_netem_2 PROPERTIES
        LABELS "netns;m1;interop" TIMEOUT 600)
    endif()
    # M1 footprint gate: the Linux sockets build carries no native stack, driver, DHCP or
    # platform code; the TAP build carries no virtio or platform code.
    add_test(NAME m1_footprint_linux COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
      $<TARGET_FILE:web_app_linux> --forbid "vtr::net::" --forbid "vtr::tcp::" --forbid "vtr::ip::"
      --forbid "vtr::ethernet::" --forbid "vtr::dhcp::" --forbid "vtr::virtio::" --forbid "vtr::platform::"
      --forbid "spsc_ring" --forbid "mpsc_ring" --forbid "wake_flag" --forbid "uring::doorbell"
      --forbid "pipelined_client" --forbid "scripted_stream"
      --forbid "vtr::nvme::" --forbid "vtr::exfat::" --forbid "vtr::fat::" --forbid "block_file"
      --require "vtr::uring::" --require "vtr::mdns::" --require "vtr::http::" ${m1_forbid_tls})
    add_test(NAME m1_footprint_tap COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
      $<TARGET_FILE:web_app_tap> --forbid "vtr::virtio::" --forbid "vtr::platform::"
      --forbid "response_stream" --forbid "body_reader" --forbid "serve_bulk" --forbid "bulk_session"
      --forbid "spsc_ring" --forbid "mpsc_ring" --forbid "wake_flag" --forbid "uring::doorbell"
      --forbid "vtr::nvme::" --forbid "vtr::exfat::" --forbid "vtr::fat::" --forbid "block_file"
      --require "vtr::net::stack" --require "vtr::dhcp::" --require "vtr::uring::"
      --require "stack::on_tcp" ${m1_forbid_ipv6} ${m1_forbid_tls})
    add_test(NAME m1_footprint_tap_test COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
      $<TARGET_FILE:web_app_tap_test> --require "serve_bulk" ${m1_forbid_tls})
    set_tests_properties(m1_footprint_linux m1_footprint_tap m1_footprint_tap_test PROPERTIES
      LABELS "m1;footprint")
  endif()
  if(TARGET web_app_linux_tls AND VTR_BUILD_TESTS)
    # M4: the TLS builds serve HTTP on 80 and HTTPS on 443 (curl, TLS 1.3, a certificate
    # made fresh for vtr.local), both at once and each under a flood of the other.
    if(VTR_URING_RUNS)
      add_test(NAME m1_linux_sockets_https COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py linux-sockets $<TARGET_FILE:web_app_linux_tls> --https)
      add_test(NAME m1_linux_tap_https COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py linux-tap $<TARGET_FILE:web_app_tap_tls_test>
        --https)
      add_test(NAME m1_linux_tap_https_shipped COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/m1_test.py linux-tap $<TARGET_FILE:web_app_tap_tls>
        --https --shipped)
      set_tests_properties(m1_linux_sockets_https m1_linux_tap_https m1_linux_tap_https_shipped
        PROPERTIES LABELS "netns;m1" TIMEOUT 240)
      # A key that is not the leaf's, malformed key and chain files and port options that are
      # not ports are refused at startup, before anything is opened (review M4RR-5).
      add_test(NAME m1_tls_startup_refused COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/startup_refused.py $<TARGET_FILE:web_app_linux_tls>
        $<TARGET_FILE:web_app_tap_tls>)
      set_tests_properties(m1_tls_startup_refused PROPERTIES LABELS "m1" TIMEOUT 120)
    endif()
    # Positive controls: the TLS builds carry TLS's server side and the DRBG.
    add_test(NAME m1_footprint_linux_tls COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
      $<TARGET_FILE:web_app_linux_tls> ${m1_require_tls} --require "vtr::uring::"
      --forbid "vtr::net::" --forbid "vtr::dhcp::")
    foreach(v "" "_test") # m1_footprint_tap_tls (shipped) and m1_footprint_tap_tls_test
      add_test(NAME m1_footprint_tap_tls${v} COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_app_tap_tls${v}>
        ${m1_require_tls} --require "vtr::net::stack" --require "vtr::dhcp::"
        --forbid "vtr::virtio::" --forbid "serve_bulk" ${m1_forbid_ipv6})
      set_tests_properties(m1_footprint_tap_tls${v} PROPERTIES LABELS "m1;footprint")
    endforeach()
    set_tests_properties(m1_footprint_linux_tls PROPERTIES LABELS "m1;footprint")
  endif()
endif()
