# What every web-app build file (CMakeLists.txt includes them) shares: the app's own
# components, the footprint gates' symbol lists, and the twins' helpers and sources.

# The components app.hpp uses on every composition; a build adds its network's.
set(web_app_deps http mdns web telemetry executor pools)
# What the hosted TLS builds add: TLS, and the CPU's features for it (vtr-app.cmake).
include(${VTR_ROOT}/cmake/vtr-app.cmake)
set(web_app_tls_deps tls tls-stream ${vtr_web_host_cpu_deps})

# The native-stack images are IPv4 with TCP: none of IPv6 is linked (decision 0043). The
# list is netstack's (netstack_ipv6_linked shows its names match).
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
  --require "hmac_drbg" --require "web_host::https_server<" --require "vtr::http::"
  --forbid "vtr::tls::client<")

if(NOT VTR_FREESTANDING)
  # The twins' hand-written tests take vtr_test's time scale (vtr.cmake: three times under
  # ASan, twenty under an emulator); `seconds` is the plain build's limit. Each runs a twin
  # whose target name begins its own (m1_sim_https_budget runs m1_sim_https): the longest
  # such target is its build-target label (cmake/README.md, "Test labels"), so a stage
  # that builds only what its tests run builds the twin.
  function(m1_sim_props test labels seconds)
    math(EXPR t "${seconds} * ${VTR_TEST_TIME_SCALE}")
    string(REPLACE "_" ";" parts "${test}")
    set(binary "")
    set(prefix "")
    foreach(p IN LISTS parts)
      string(APPEND prefix "${p}")
      if(TARGET ${prefix})
        set(binary ${prefix})
      endif()
      string(APPEND prefix "_")
    endforeach()
    if(NOT binary)
      message(FATAL_ERROR "m1_sim_props: no twin target begins the test name ${test}")
    endif()
    set_tests_properties(${test} PROPERTIES LABELS "${labels};build-target:${binary}"
      TIMEOUT ${t})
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
  # A failed segment port (sim/long_runs.cpp): the board's bridge and the flood's drain
  # count its failures and wait each out (host.hpp's port_failures), as <binary>_port.
  function(m1_sim_port_failure binary)
    add_test(NAME ${binary}_port COMMAND ${binary} "a failed")
    m1_sim_props(${binary}_port "m1;sim" 60)
  endfunction()
  set(m1_fault_rows loss duplication corruption "vouched corruption" jitter "every fault")
  # The twin's sources (sim/twin.hpp): the peers, the scenarios and the long runs, with a
  # board's host (sim/board_*.cpp) and, but on the Pi boards, the app's environment
  # (sim/env.cpp); the TLS build's twin adds its own scenarios (sim/https.cpp).
  set(m1_sim_common sim/peers.cpp sim/scenarios.cpp sim/long_runs.cpp)
  set(m1_sim_sources ${m1_sim_common} sim/env.cpp sim/board_nic.cpp)
  # The resources whose shortage the virtio twin and the TLS twin each run (one test per
  # resource): each names one TEST_CASE in sim/scenarios.cpp ("m1-sim exhausted: <what>").
  set(m1_shortages "connection buffer" "response buffer" "mDNS buffer" "DHCP buffer"
    "transmit buffer" "device receive" "receive swap" "reassembly pool"
    "device transmit ring" "segmentation frame pool" "application pages" "request arena")
  # The driver-path shortages: the transmit pool (the driver's transmit path), the receive
  # pools (the ring's refill), the transmit ring (the device's), every page of the app
  # host refused (each of the board's pools held to the slabs it has), and the request
  # arenas' heap (each board routes it through its own refusing allocator).
  set(m1_board_shortages "transmit buffer" "receive swap" "device transmit ring"
    "application pages" "request arena")
  # A board's twin runs what depends on its device path (README "The twins"): the fault
  # matrix (its rows given to m1_sim_fault_rows), /stats with the board's own groups, the
  # shortages of the resources its driver touches (ARGN: the TEST_CASE names' "<what>"), the
  # idle app's wakeups, and a long run with flaps (sim/long_runs.cpp; 60 virtual hours, 10
  # on the Pi boards). The scenarios that do not (the app's own pools, the bulk services'
  # timeouts and accept, a week) are the virtio twin's.
  function(m1_sim_board binary)
    add_test(NAME ${binary}_stats COMMAND ${binary} "/stats")
    m1_sim_props(${binary}_stats "m1;sim" 60)
    add_test(NAME ${binary}_idle COMMAND ${binary} "an idle app wakes")
    m1_sim_props(${binary}_idle "m1;sim" 60)
    m1_sim_port_failure(${binary})
    add_test(NAME ${binary}_long COMMAND ${binary} "a long run with renewals")
    m1_sim_props(${binary}_long "m1;sim" 90)
    foreach(r IN LISTS ARGN)
      string(REPLACE " " "_" n "${r}")
      string(TOLOWER "${n}" n)
      add_test(NAME ${binary}_exhausted_${n} COMMAND ${binary} "m1-sim exhausted: ${r}")
      m1_sim_props(${binary}_exhausted_${n} "m1;sim" 60)
    endforeach()
  endfunction()
  # One test per resource of `shortages` on `binary`, `seconds` each.
  function(m1_sim_shortages binary prefix seconds)
    foreach(r IN LISTS ARGN)
      string(REPLACE " " "_" n "${r}")
      string(TOLOWER "${n}" n)
      add_test(NAME ${prefix}_exhausted_${n} COMMAND ${binary} "m1-sim exhausted: ${r}")
      m1_sim_props(${prefix}_exhausted_${n} "m1;sim" ${seconds})
    endforeach()
  endfunction()
endif()
