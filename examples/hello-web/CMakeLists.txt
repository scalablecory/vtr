# hello-web: the one-screen REST hello world (hello.cpp) on every web host
# (platforms/web-host): a Linux process on io_uring, a UEFI image, and its simulated twin.
include(${VTR_ROOT}/cmake/vtr-app.cmake)
# The tests of /fail's page check where its coroutine waits in a build with VTR_ASYNC_FRAMES.
set(hello_async_frames "")
if(VTR_ASYNC_FRAMES)
  set(hello_async_frames --async-frames)
endif()
# The dashboard (decision 0116 item 1): dashboard.html embedded as <hello_web/dashboard.hpp>
# (hello_web::dashboard), regenerated when the file changes, for every target here. A page
# over 3,584 bytes (the UEFI host's response buffer less the head's room) is refused, so it
# fits one buffered response on every host.
set(dashboard_html ${CMAKE_CURRENT_SOURCE_DIR}/dashboard.html)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${dashboard_html})
file(READ ${dashboard_html} dashboard_text)
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/hello_web/dashboard.hpp CONTENT
  "// Generated from examples/hello-web/dashboard.html by its CMakeLists.txt: edit the page.
#pragma once
#include <string_view>
namespace hello_web {
inline constexpr std::string_view dashboard = R\"vtrpage(@dashboard_text@)vtrpage\";
static_assert(dashboard.size() <= 3584, \"dashboard.html: at most 3,584 bytes (decision 0116)\");
} // namespace hello_web
" @ONLY)
# The metrics panel's script (decision 0116 amendment A1): metrics.js embedded as
# <hello_web/metrics_js.hpp> (hello_web::metrics_js), served at /metrics.js, bounded as the
# page is.
set(metrics_js ${CMAKE_CURRENT_SOURCE_DIR}/metrics.js)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${metrics_js})
file(READ ${metrics_js} metrics_js_text)
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/hello_web/metrics_js.hpp CONTENT
  "// Generated from examples/hello-web/metrics.js by its CMakeLists.txt: edit the script.
#pragma once
#include <string_view>
namespace hello_web {
inline constexpr std::string_view metrics_js = R\"vtrpage(@metrics_js_text@)vtrpage\";
static_assert(metrics_js.size() <= 3584, \"metrics.js: at most 3,584 bytes (decision 0116)\");
} // namespace hello_web
" @ONLY)
# The log panel's script (decision 0116 amendment A2): log.js embedded as
# <hello_web/log_js.hpp> (hello_web::log_js), served at /log.js, bounded as the page is.
set(log_js ${CMAKE_CURRENT_SOURCE_DIR}/log.js)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${log_js})
file(READ ${log_js} log_js_text)
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/hello_web/log_js.hpp CONTENT
  "// Generated from examples/hello-web/log.js by its CMakeLists.txt: edit the script.
#pragma once
#include <string_view>
namespace hello_web {
inline constexpr std::string_view log_js = R\"vtrpage(@log_js_text@)vtrpage\";
static_assert(log_js.size() <= 3584, \"log.js: at most 3,584 bytes (decision 0116)\");
} // namespace hello_web
" @ONLY)
# The operations panel's script (12g j4): waterfall.js embedded as
# <hello_web/waterfall_js.hpp> (hello_web::waterfall_js), served at /waterfall.js, bounded as
# the page is. It draws the display's lanes and zones from the log panel's /log feed.
set(waterfall_js ${CMAKE_CURRENT_SOURCE_DIR}/waterfall.js)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${waterfall_js})
file(READ ${waterfall_js} waterfall_js_text)
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/hello_web/waterfall_js.hpp CONTENT
  "// Generated from examples/hello-web/waterfall.js by its CMakeLists.txt: edit the script.
#pragma once
#include <string_view>
namespace hello_web {
inline constexpr std::string_view waterfall_js = R\"vtrpage(@waterfall_js_text@)vtrpage\";
static_assert(waterfall_js.size() <= 3584, \"waterfall.js: at most 3,584 bytes (decision 0116)\");
} // namespace hello_web
" @ONLY)
# The operations panel's zones and their chains: zones.js embedded as
# <hello_web/zones_js.hpp> (hello_web::zones_js), served at /zones.js, bounded as the page
# is. It draws waterfall.js's lines a row each and marks the chain of the row pointed at.
set(zones_js ${CMAKE_CURRENT_SOURCE_DIR}/zones.js)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${zones_js})
file(READ ${zones_js} zones_js_text)
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/hello_web/zones_js.hpp CONTENT
  "// Generated from examples/hello-web/zones.js by its CMakeLists.txt: edit the script.
#pragma once
#include <string_view>
namespace hello_web {
inline constexpr std::string_view zones_js = R\"vtrpage(@zones_js_text@)vtrpage\";
static_assert(zones_js.size() <= 3584, \"zones.js: at most 3,584 bytes (decision 0116)\");
} // namespace hello_web
" @ONLY)
include_directories(${CMAKE_CURRENT_BINARY_DIR}/generated)
# Clock and chart script, separate from the styled page; the same response bound.
set(dashboard_js ${CMAKE_CURRENT_SOURCE_DIR}/dashboard.js)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${dashboard_js})
file(READ ${dashboard_js} dashboard_js_text)
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/hello_web/dashboard_js.hpp CONTENT
  "// Generated from examples/hello-web/dashboard.js: edit the script.
#pragma once
#include <string_view>
namespace hello_web {
inline constexpr std::string_view dashboard_js = R\"vtrpage(@dashboard_js_text@)vtrpage\";
static_assert(dashboard_js.size() <= 3584, \"dashboard.js: at most 3,584 bytes (decision 0116)\");
} // namespace hello_web
" @ONLY)
# The dashboard's waits (decision 0244 amendment A4): log.js, zones.js and waterfall.js in
# Node, given /log's lines; skipped without node.
if(NOT VTR_FREESTANDING AND VTR_BUILD_TESTS)
  add_test(NAME hello_web_dashboard_waits COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/dashboard_waits_test.py)
  set_tests_properties(hello_web_dashboard_waits PROPERTIES
    LABELS build-nothing TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
# TRACES: hello.cpp passes web::error_page, which shows the trace of every throw (the
# capture linked on every host) and names its functions (exported symbols on Linux).
# EVENT_LOG and DISPLAY: hello.cpp passes web::event_log (decision 0108 item 25): the log's
# components, and on UEFI the display's entry, so the log shows on the screen too.
# tls to http2: web::https{} and web::h2{} (decisions 0103 and 0108 items 14, 18 and 19):
# TLS 1.3 on a self-signed certificate the host issues, HTTP/2 by ALPN.
# mdns and dhcp6: hello.cpp passes web::mdns and web::ipv6 (decision 0108 items 29 and 30),
# served on UEFI and in the twin; the Linux host serves IPv6 on dual-stack listeners (the
# OS owns the addresses) and mDNS on the interface of its default route.
# web-json: hello.cpp's item is JSON in and out (decision 0108 items 1 to 7).
# LINK_LOCAL: hello.cpp passes web::link_local (decision 0112): an IPv4 link-local address
# when DHCP gives none, on UEFI and in the twin.
# stability: hello.cpp passes web::stability (decision 0116 item 6), the clock's ADEV, MDEV
# and TDEV at /stability.
# canvas and theme: hello.cpp passes web::zoned_display, the display drawn as zones, in the
# colours of the one theme colors.cpp checks, which /theme.css serves to the dashboard.
vtr_app(NAME hello_web SOURCES hello.cpp colors.cpp DEPS tls tls-stream crypto x509 random telemetry http2 http3 mdns dhcp6 web-json stability canvas theme TRACES EVENT_LOG DISPLAY LINK_LOCAL)

if(TARGET hello_web_sim)
  # The twin: hello.cpp on the simulated host, with DNS, an upstream and link faults;
  # (twin_ipv6.cpp) on a dual-stack and an IPv6-only segment with a router and DHCPv6;
  # (twin_https.cpp) over HTTPS/1.1 and HTTPS/2 with the self-signed leaf checked;
  # (twin_mdns.cpp) found as vtr.local; (twin_json.cpp) items posted and read as JSON, and
  # each refusal; (twin_link_local.cpp) with no DHCP, on a 169.254/16 address until a lease;
  # (twin_limits.cpp) under a small connection limit, and the limit's arithmetic;
  # (twin_metrics.cpp) /metrics and its panel's script.
  vtr_test(NAME hello_web_twin
    SOURCES sim/twin_test.cpp sim/twin_ipv6.cpp sim/twin_https.cpp sim/twin_mdns.cpp
      sim/twin_json.cpp sim/twin_link_local.cpp sim/twin_limits.cpp sim/twin_metrics.cpp
      sim/twin_ntp4.cpp
    LABELS "sim"
    DEPS web dns netstack simulation executor pools dhcp6 mdns tls tls-stream crypto x509
      random http2 web-json)
  if(TARGET hello_web_twin)
    target_link_libraries(hello_web_twin PRIVATE hello_web_sim)
    # The error page's trace names hello.cpp's functions and classes them (decisions 0105
    # and 0107 item 10): the name table appended to the test binary, classed by hello.cpp,
    # and the exported symbols for what the table does not hold.
    set_target_properties(hello_web_twin PROPERTIES ENABLE_EXPORTS ON)
    vtr_trace_names(TARGET hello_web_twin APP_SOURCES hello.cpp)
  endif()
  # The twin over HTTP/3 (twin_h3.cpp): pages over QUIC with link faults, Alt-Svc on both
  # TCP ports, the awaited, pulling and streaming routes, a refused connection state.
  vtr_test(NAME hello_web_h3_twin SOURCES sim/twin_h3.cpp LABELS "sim"
    DEPS web dns netstack simulation executor pools tls tls-stream crypto x509 random http3
      quic dhcp6)
  if(TARGET hello_web_h3_twin)
    target_link_libraries(hello_web_h3_twin PRIVATE hello_web_sim)
  endif()
  # The twin of platforms/hyperv-x86_64's hello_web_hyperv (decision 0208): the cases above with
  # the application's host on a NetVSC adapter of the simulated VMBus host (hyperv_link.hpp),
  # and what that host does to the adapter (twin_hyperv.cpp). twin_ntp4.cpp's host has a network
  # of its own. x86-64 hosts only, as hal/hyperv is.
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    vtr_test(NAME hello_web_twin_hyperv
      SOURCES sim/twin_hyperv.cpp sim/twin_test.cpp sim/twin_ipv6.cpp sim/twin_https.cpp
        sim/twin_mdns.cpp sim/twin_json.cpp sim/twin_link_local.cpp sim/twin_limits.cpp
        sim/twin_metrics.cpp sim/twin_h3.cpp
      LABELS "sim"
      DEPS web dns netstack simulation executor pools dhcp6 mdns tls tls-stream crypto x509
        random http2 http3 quic web-json hyperv)
    if(TARGET hello_web_twin_hyperv)
      target_link_libraries(hello_web_twin_hyperv PRIVATE hello_web_sim)
      target_compile_definitions(hello_web_twin_hyperv PRIVATE HELLO_TWIN_HYPERV)
      target_include_directories(hello_web_twin_hyperv PRIVATE
        ${VTR_ROOT}/platforms/web-host/hyperv/include)
      set_target_properties(hello_web_twin_hyperv PROPERTIES ENABLE_EXPORTS ON)
      vtr_trace_names(TARGET hello_web_twin_hyperv APP_SOURCES hello.cpp)
    endif()
  endif()
  # The twin under a refusing page source (decision 0113 item 11): SYNs dropped or answered
  # with cookies, no receive buffer posted, a refused arena answered 503, then recovery.
  vtr_test(NAME hello_web_pages_twin SOURCES sim/twin_pages.cpp LABELS "sim"
    DEPS web netstack simulation executor pools)
  if(TARGET hello_web_pages_twin)
    target_link_libraries(hello_web_pages_twin PRIVATE hello_web_sim)
  endif()
  # hello.cpp's memory per request (the showcase's numbers): its route table served over
  # simulated streams as the hosts serve it, the default pool's allocations and the arena's
  # peak per request. The file includes hello.cpp; hello_web_sim gives it hello.cpp's
  # dependencies and host headers.
  vtr_test(NAME hello_web_memory SOURCES sim/memory_test.cpp LABELS "sim"
    DEPS web simulation executor web-json)
  if(TARGET hello_web_memory)
    target_link_libraries(hello_web_memory PRIVATE hello_web_sim)
  endif()
endif()

# A test program (tests/events_app.cpp): the hosts' wiring hello.cpp does not reach, on the
# Linux, simulated and UEFI hosts. An awaited route and a fetch, web::https on given credentials
# and web::event_log, no web::ntp. DISPLAY without web::zoned_display: the image's display
# shows the log as text_grid's grid, the one image that does (hello_web_events_qemu checks
# its pixels).
vtr_app(NAME hello_web_events SOURCES tests/events_app.cpp DEPS tls tls-stream crypto x509 random
  telemetry HOSTS linux sim uefi EVENT_LOG DISPLAY)
if(TARGET hello_web_events_sim)
  # The twin: the awaited answers and throws, the fetcher's lookups and the TLS handshakes
  # in the event log; the live log at /log (sim/live_log_twin_test.cpp).
  vtr_test(NAME hello_web_events_twin SOURCES sim/events_twin_test.cpp sim/live_log_twin_test.cpp
    LABELS "sim"
    DEPS web dns netstack simulation executor pools tls tls-stream crypto x509 random log)
  if(TARGET hello_web_events_twin)
    target_link_libraries(hello_web_events_twin PRIVATE hello_web_events_sim)
  endif()
  # A sink whose UTC setters take only the offset must not compile with host_events
  # (tests/events_refused.cpp): case 0, sinks it accepts, must compile; each other case must
  # fail with its static_assert's message. The include directories and definitions are the
  # simulated host's, in a response file.
  if(VTR_COMPILE_TESTS)
    set(events_refused_flags ${CMAKE_CURRENT_BINARY_DIR}/events_refused_flags.rsp)
    set(events_includes "$<TARGET_PROPERTY:hello_web_events_sim,INCLUDE_DIRECTORIES>")
    set(events_definitions "$<TARGET_PROPERTY:hello_web_events_sim,COMPILE_DEFINITIONS>")
    file(GENERATE OUTPUT ${events_refused_flags} CONTENT
      "-I$<JOIN:${events_includes},\n-I>\n$<$<BOOL:${events_definitions}>:-D$<JOIN:${events_definitions},\n-D>>\n")
    set(events_refused_expect "compiles" "set_utc_offset takes" "set_approximate_utc_offset takes")
    foreach(n 0 1 2)
      add_test(NAME hello_web_events_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
        -fsyntax-only -DVTR_CASE=${n} @${events_refused_flags}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/events_refused.cpp)
      set_tests_properties(hello_web_events_refused_${n} PROPERTIES TIMEOUT 60
        LABELS build-nothing)
      if(NOT n EQUAL 0)
        list(GET events_refused_expect ${n} expect)
        set_tests_properties(hello_web_events_refused_${n} PROPERTIES
          PASS_REGULAR_EXPRESSION "${expect}")
      endif()
    endforeach()
    # The hosts' fetcher choice (tests/fetcher6_refused.cpp): web::fetcher6 without
    # web::ipv6, and web::fetcher with it, must not compile; case 0, the pairings accepted.
    set(fetcher6_refused_expect "compiles" "web::fetcher6 needs web::ipv6"
      "with web::ipv6 a handler takes web::fetcher6")
    foreach(n 0 1 2)
      add_test(NAME hello_web_fetcher6_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
        -fsyntax-only -DVTR_CASE=${n} @${events_refused_flags}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/fetcher6_refused.cpp)
      set_tests_properties(hello_web_fetcher6_refused_${n} PROPERTIES TIMEOUT 60
        LABELS build-nothing)
      if(NOT n EQUAL 0)
        list(GET fetcher6_refused_expect ${n} expect)
        set_tests_properties(hello_web_fetcher6_refused_${n} PROPERTIES
          PASS_REGULAR_EXPRESSION "${expect}")
      endif()
    endforeach()
  endif()
endif()
if(NOT VTR_FREESTANDING AND VTR_BUILD_TESTS AND VTR_URING_RUNS AND TARGET hello_web_events)
  # Without web::ntp the realtime clock is the Date source, on both schemes; the event log
  # on stderr.
  add_test(NAME hello_web_events_linux COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/events_linux_test.py $<TARGET_FILE:hello_web_events>
    ${VTR_ROOT}/examples/web-app/tests/test_ca.pem)
  set_tests_properties(hello_web_events_linux PROPERTIES
    LABELS "netns;build-target:hello_web_events" TIMEOUT 60)
  # --dns-timeout-ms on the fetcher's resolver: a name server that never answers, /fetch 502
  # after the two short rounds, the questions a round's wait apart, the timed-out line.
  add_test(NAME hello_web_fetch_timeout_linux COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/fetch_timeout_linux_test.py
    $<TARGET_FILE:hello_web_events>)
  set_tests_properties(hello_web_fetch_timeout_linux PROPERTIES
    LABELS "netns;build-target:hello_web_events" TIMEOUT 60)
endif()
if(VTR_BUILD_TESTS AND TARGET hello_web_events)
  if(VTR_FREESTANDING)
    # On a display (q35's VGA at 1280x800, AArch64's ramfb) the text grid's screendump is
    # checked against the console's lines.
    if(VTR_UEFI_ARCH STREQUAL "x86_64")
      set(events_display VGA,xres=1280,yres=800)
    else()
      set(events_display ramfb)
    endif()
    add_test(NAME hello_web_events_qemu COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/events_qemu_test.py
      $<TARGET_FILE_DIR:hello_web_events>/hello_web_events.img --arch ${VTR_UEFI_ARCH}
      --display ${events_display})
    set_tests_properties(hello_web_events_qemu PROPERTIES
      LABELS "netns;qemu;build-target:hello_web_events" TIMEOUT 60)
  endif()
  # web::https given credentials (web::https<web::tls_credentials>): the TLS server, and
  # nothing of the self-signed identity or x509's writer, which hello_web_footprint_https
  # requires of web::https{}; without web::h3, none of HTTP/3, QPACK, QUIC or Alt-Svc.
  add_test(NAME hello_web_footprint_given_credentials COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web_events>
    --require "web_host::https_server<" --forbid "web_host::self_signed"
    --forbid "vtr::x509::der::writer" --forbid "vtr::http3::" --forbid "vtr::qpack::"
    --forbid "vtr::quic::" --forbid "alt_svc")
  set_tests_properties(hello_web_footprint_given_credentials PROPERTIES
    LABELS "footprint;build-target:hello_web_events" TIMEOUT 60)
endif()
# The same program with web::ipv6 (HELLO_EVENTS_IPV6): its fetcher (web::fetcher6) asks
# AAAA and A and connects over IPv6 first (decision 0108 item 33), on every host.
vtr_app(NAME hello_web_events6 SOURCES tests/events_app.cpp DEPS tls tls-stream crypto x509
  random telemetry dhcp6 HOSTS linux sim uefi EVENT_LOG)
foreach(target IN ITEMS hello_web_events6 hello_web_events6_sim)
  if(TARGET ${target})
    target_compile_definitions(${target} PRIVATE HELLO_EVENTS_IPV6=1)
  endif()
endforeach()
if(TARGET hello_web_events6_sim)
  # The fetcher6 on the simulated host: AAAA asked, over IPv6 from the SLAAC address, A
  # alone over IPv4, and DHCPv6's DNS server on an IPv6-only segment.
  vtr_test(NAME hello_web_events6_twin SOURCES sim/events6_twin_test.cpp LABELS "sim"
    DEPS web dns netstack simulation executor pools dhcp6 tls tls-stream crypto x509 random
      log)
  if(TARGET hello_web_events6_twin)
    target_link_libraries(hello_web_events6_twin PRIVATE hello_web_events6_sim)
  endif()
endif()
if(NOT VTR_FREESTANDING AND VTR_BUILD_TESTS AND VTR_URING_RUNS AND TARGET hello_web_events6)
  add_test(NAME hello_web_events6_linux COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/events_linux_test.py $<TARGET_FILE:hello_web_events6>
    ${VTR_ROOT}/examples/web-app/tests/test_ca.pem --ipv6)
  set_tests_properties(hello_web_events6_linux PROPERTIES
    LABELS "netns;build-target:hello_web_events6" TIMEOUT 60)
endif()
# The UEFI host's fetcher6_for in an IPv6 lab (tests/events_qemu_test.py --ipv6): the lease
# names no DNS server, so upstream.test is looked up at DHCPv6's and fetched over IPv6 from
# the SLAAC address, then over IPv4 once IPv6 is refused.
if(VTR_FREESTANDING AND VTR_BUILD_TESTS AND TARGET hello_web_events6)
  add_test(NAME hello_web_events6_qemu COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/events_qemu_test.py
    $<TARGET_FILE_DIR:hello_web_events6>/hello_web_events6.img --arch ${VTR_UEFI_ARCH} --ipv6)
  set_tests_properties(hello_web_events6_qemu PROPERTIES
    LABELS "netns;qemu;build-target:hello_web_events6" TIMEOUT 60)
endif()
# The same program with web::h2 and no web::h3 (HELLO_EVENTS_H2): port 80 announces HTTP/2
# by Alt-Svc, the HTTPS port nothing (decision 0108 item 17), on the simulated host
# (hello_web_events_h2_twin); the Linux and UEFI builds compile that host's part.
vtr_app(NAME hello_web_events_h2 SOURCES tests/events_app.cpp DEPS tls tls-stream crypto x509
  random telemetry http2 EVENT_LOG)
foreach(target IN ITEMS hello_web_events_h2 hello_web_events_h2_sim)
  if(TARGET ${target})
    target_compile_definitions(${target} PRIVATE HELLO_EVENTS_H2=1)
  endif()
endforeach()
if(TARGET hello_web_events_h2_sim)
  vtr_test(NAME hello_web_events_h2_twin SOURCES sim/events_h2_twin_test.cpp LABELS "sim"
    DEPS web netstack simulation executor pools tls tls-stream crypto x509 random http2)
  if(TARGET hello_web_events_h2_twin)
    target_link_libraries(hello_web_events_h2_twin PRIVATE hello_web_events_h2_sim)
  endif()
endif()
# The same program with web::h3 and no web::ipv6 (HELLO_EVENTS_H3), on the simulated host
# alone: HTTP/3 on an IPv4-only UDP socket, its peers' addresses IPv4 in the event log
# (hello_web_events_h3_twin).
vtr_app(NAME hello_web_events_h3 SOURCES tests/events_app.cpp DEPS tls tls-stream crypto x509
  random telemetry http3 quic HOSTS sim EVENT_LOG)
if(TARGET hello_web_events_h3_sim)
  target_compile_definitions(hello_web_events_h3_sim PRIVATE HELLO_EVENTS_H3=1)
  vtr_test(NAME hello_web_events_h3_twin SOURCES sim/events_h3_twin_test.cpp LABELS "sim"
    DEPS web netstack simulation executor pools tls tls-stream crypto x509 random http3 quic)
  if(TARGET hello_web_events_h3_twin)
    target_link_libraries(hello_web_events_h3_twin PRIVATE hello_web_events_h3_sim)
  endif()
endif()
# The same program with web::mdns("uncovered") (HELLO_EVENTS_UNCOVERED), on the Linux host
# alone: the given leaf covers vtr.local only, so the host panics at start, as the other
# hosts do (web_host::require_leaf_covers; their check is hello_web_twin's).
vtr_app(NAME hello_web_events_uncovered SOURCES tests/events_app.cpp DEPS tls tls-stream crypto
  x509 random telemetry mdns HOSTS linux EVENT_LOG)
if(TARGET hello_web_events_uncovered)
  target_compile_definitions(hello_web_events_uncovered PRIVATE HELLO_EVENTS_UNCOVERED=1)
endif()
if(NOT VTR_FREESTANDING AND VTR_BUILD_TESTS AND VTR_URING_RUNS AND
   TARGET hello_web_events_uncovered)
  add_test(NAME hello_web_uncovered_linux COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/uncovered_linux_test.py
    $<TARGET_FILE:hello_web_events_uncovered>)
  set_tests_properties(hello_web_uncovered_linux PROPERTIES
    LABELS "netns;build-target:hello_web_events_uncovered" TIMEOUT 60)
endif()
# A test program (tests/services_app.cpp) on the Linux host alone: web::test_services and
# web::mdns without web::ipv6. Discard and chargen served, refused without
# CAP_NET_BIND_SERVICE; the mDNS part's notices with no interface to answer on.
vtr_app(NAME hello_web_services SOURCES tests/services_app.cpp DEPS mdns HOSTS linux)
# The UEFI host's lease resolver over a scripted lease and resolver
# (tests/lease_resolver_test.cpp; the header is the common one, so it runs hosted).
if(NOT VTR_FREESTANDING)
  vtr_test(NAME hello_web_lease_resolver SOURCES tests/lease_resolver_test.cpp DEPS dns executor)
  if(TARGET hello_web_lease_resolver)
    target_include_directories(hello_web_lease_resolver PRIVATE
      ${VTR_ROOT}/platforms/web-host/common/include)
  endif()
  # The UEFI host's console queue and its size in the event-log option
  # (tests/console_queue_test.cpp; web_host/console_queue.hpp is common, so it runs hosted).
  vtr_test(NAME hello_web_console_queue SOURCES tests/console_queue_test.cpp
    DEPS log allocators)
  if(TARGET hello_web_console_queue)
    target_include_directories(hello_web_console_queue PRIVATE
      ${VTR_ROOT}/platforms/web-host/common/include)
  endif()
  # The UEFI host's display in its sink fan-out (tests/display_out_test.cpp;
  # web_host/display_out.hpp is common, so it runs hosted): the clock's changes reach the
  # display's sink with their instants, through host_events.
  vtr_test(NAME hello_web_display_out SOURCES tests/display_out_test.cpp
    DEPS log text-grid http dns ntp timebase)
  if(TARGET hello_web_display_out)
    target_include_directories(hello_web_display_out PRIVATE
      ${VTR_ROOT}/platforms/web-host/common/include)
  endif()
  # The event log's request ends over TLS (tests/delivery_test.cpp; web_host/delivery.hpp
  # is common, so it runs hosted) against a scripted TCP stream and TLS state.
  vtr_test(NAME hello_web_delivery SOURCES tests/delivery_test.cpp DEPS coro pools async-io
    REFUSES_NTH)
  if(TARGET hello_web_delivery)
    target_include_directories(hello_web_delivery PRIVATE
      ${VTR_ROOT}/platforms/web-host/common/include)
  endif()
endif()
# hello-web's HTTP/3 path serving a directory (qns/qns.cpp): the QUIC interop runner's
# http3 case's server (tools/interop/qns/run_endpoint.sh), and its name check's test.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT VTR_FREESTANDING)
  vtr_example(NAME hello_web_qns SOURCES qns/qns.cpp
    DEPS web http http3 quic tls crypto x509 random random-linux uring executor pools
    telemetry tls-stream ${vtr_web_host_cpu_deps})
  if(TARGET hello_web_qns)
    target_include_directories(hello_web_qns PRIVATE ${VTR_ROOT}/platforms/web-host/linux/include
      ${VTR_ROOT}/platforms/web-host/common/include)
  endif()
  vtr_test(NAME hello_web_qns_names SOURCES tests/www_name_test.cpp)
  # hello_web_qns against curl over HTTP/3 on loopback (tests/qns_test.py); exit 77, a
  # skip, without curl's HTTP/3 build.
  if(VTR_BUILD_TESTS AND TARGET hello_web_qns)
    add_test(NAME hello_web_qns_files COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/qns_test.py $<TARGET_FILE:hello_web_qns>)
    set_tests_properties(hello_web_qns_files PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77
      LABELS "uring;build-target:hello_web_qns")
  endif()
  # The QUIC interop runner's http3 case (decision 0221) with hello_web_qns's server against
  # each peer's client, as quic's CMakeLists registers the others: the interop-runner
  # stage alone, one at a time, exit 77 (a skip) without the runner, its images or Docker.
  if(VTR_BUILD_TESTS AND TARGET hello_web_qns AND TARGET quic_hq AND NOT CMAKE_CROSSCOMPILING)
    foreach(peer quic-go ngtcp2)
      string(REPLACE "-" "_" test_name "quic_runner_${peer}_http3")
      add_test(NAME ${test_name} COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/interop/interop_runner.py http3 ${peer} $<TARGET_FILE:quic_hq>
        $<TARGET_FILE:hello_web_qns>)
      set_tests_properties(${test_name} PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77
        RESOURCE_LOCK quic_interop_runner
        LABELS "interop-runner;uring;build-target:quic_hq;build-target:hello_web_qns")
    endforeach()
  endif()
endif()
# The Linux host's reading of rtnetlink link messages (tests/interface_test.cpp).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT VTR_FREESTANDING)
  vtr_test(NAME hello_web_interface SOURCES tests/interface_test.cpp DEPS mdns async-io)
  if(TARGET hello_web_interface)
    target_include_directories(hello_web_interface PRIVATE
      ${VTR_ROOT}/platforms/web-host/linux/include)
  endif()
endif()
if(NOT VTR_FREESTANDING AND VTR_BUILD_TESTS AND VTR_URING_RUNS AND TARGET hello_web_services)
  add_test(NAME hello_web_services_linux COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/services_linux_test.py $<TARGET_FILE:hello_web_services>)
  set_tests_properties(hello_web_services_linux PROPERTIES
    LABELS "netns;build-target:hello_web_services" TIMEOUT 60)
endif()
# A test program (tests/many_app.cpp) on the Linux host alone: web::connection_limit{1200},
# held whole at once over loopback (tests/many_linux_test.py): every one served, the next
# answered 503 (decision 0124: the ring grows with the connections).
vtr_app(NAME hello_web_many SOURCES tests/many_app.cpp HOSTS linux)
if(NOT VTR_FREESTANDING AND VTR_BUILD_TESTS AND VTR_URING_RUNS AND TARGET hello_web_many)
  add_test(NAME hello_web_many_linux COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/many_linux_test.py $<TARGET_FILE:hello_web_many>)
  set_tests_properties(hello_web_many_linux PROPERTIES
    LABELS "netns;build-target:hello_web_many" TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()

if(NOT VTR_FREESTANDING AND VTR_BUILD_TESTS AND VTR_URING_RUNS AND TARGET hello_web)
  # The Linux process in a network namespace: /now and /ntp from chronyd named pool.ntp.org
  # (77, skipped, without chronyd), the routes over HTTP and HTTPS (--https-port: the
  # self-signed certificate checked by its printed pin, curl over HTTP/1.1 and HTTP/2), the
  # error page, the event log on stderr, the routes over ::1 too (web::ipv6: one dual-stack
  # listener per port), and SIGTERM's clean exit. --sanitized: the build's pages come from
  # the sanitizers' ::operator new, so /metrics has no page heap gauge.
  set(hello_sanitized "")
  if(CMAKE_CXX_FLAGS MATCHES "-fsanitize=[a-z,]*(address|thread)")
    set(hello_sanitized --sanitized)
  endif()
  add_test(NAME hello_web_linux COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_linux_test.py $<TARGET_FILE:hello_web>
    --https --h3 --error-page ${hello_async_frames} --event-log --ipv6 ${hello_sanitized})
  set_tests_properties(hello_web_linux PROPERTIES LABELS "netns;build-target:hello_web"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
  # h3spec (decision 0220) against the process's HTTP/3 port in a network namespace, its QUIC
  # and its HTTP/3 groups each a test; exit 77, a skip, without the pinned binary
  # (tools/interop/fetch-h3spec.sh). The findings it expects are tools/interop/h3spec.py's.
  if(NOT CMAKE_CROSSCOMPILING)
    foreach(group quic http3)
      add_test(NAME hello_web_h3spec_${group} COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/interop/h3spec.py ${group} hello-web $<TARGET_FILE:hello_web>)
      set_tests_properties(hello_web_h3spec_${group} PROPERTIES
        LABELS "netns;build-target:hello_web" TIMEOUT 60 SKIP_RETURN_CODE 77)
    endforeach()
  endif()
  # /now when the NTP names get no answer, a failure or a late one: --dns-timeout-ms refusing
  # values out of range, then five processes at once with short resolver timeouts, each with
  # its own resolv.conf naming a name server that answers NXDOMAIN, SERVFAIL, REFUSED, never,
  # or late; /now 503 with Retry-After 1 during the lookup and the pool's next lookup after a
  # failed one, no Date, the late answer's source added, the questions one lookup asks and no
  # more, the event log's lines, and SIGTERM's exit.
  add_test(NAME hello_web_now_linux COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/now_linux_test.py $<TARGET_FILE:hello_web>)
  set_tests_properties(hello_web_now_linux PROPERTIES LABELS "netns;build-target:hello_web"
    TIMEOUT 60)
  # The Linux process over a routed IPv6 address: a router namespace's RA gives it a SLAAC
  # address and a default route, GET / over it, and NTP over IPv6 through the router (the
  # resolv.conf's IPv6 server alone, pool.ntp.org's AAAA record; decision 0108 item 33).
  add_test(NAME hello_web_linux_routed6 COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_routed6_test.py $<TARGET_FILE:hello_web>)
  set_tests_properties(hello_web_linux_routed6 PROPERTIES LABELS "netns;build-target:hello_web"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
  # web::mdns on the Linux host (decision 0108 item 30): a dummy eth0 with a default route
  # and avahi-daemon on port 5353 first; the ready lines by the name, vtr.local's A and
  # AAAA records, avahi-resolve agreeing (skipped without avahi-daemon), GET / at the
  # address, and the moved address announced within seconds.
  add_test(NAME hello_web_mdns_linux COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_mdns_linux_test.py $<TARGET_FILE:hello_web>)
  set_tests_properties(hello_web_mdns_linux PROPERTIES LABELS "netns;build-target:hello_web"
    TIMEOUT 60)
  # An mDNS conflict (RFC 6762 9; tests/mdns_rival.py): another responder on eth0 holds
  # vtr.local first, so the process takes vtr-2.local; a client resolves it by mDNS and
  # verifies the reissued leaf by that name (SNI), the old name refused.
  add_test(NAME hello_web_mdns_linux_conflict COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_mdns_linux_test.py $<TARGET_FILE:hello_web>
    --conflict)
  set_tests_properties(hello_web_mdns_linux_conflict PROPERTIES
    LABELS "netns;build-target:hello_web" TIMEOUT 60)
endif()

if(VTR_BUILD_TESTS AND TARGET hello_web)
  # What hello_web selects it links, one gate per part (decision 0108 item 31); that an
  # application which selects none links none of them is tests/hello-minimal's gates.
  # web::https{} and web::h2{}: the TLS server, the DRBG, the host's server, the self-signed
  # issuer and HTTP/2's server; no TLS client. The router's prepared heads reach HTTP/2
  # through the host's handler (web_host::logged_handler's prepared_heads): their HPACK
  # images' table.
  add_test(NAME hello_web_footprint_https COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web>
    --require "vtr::tls::server<" --require "web_host::https_server<" --require "hmac_drbg"
    --require "self_signed::issue" --require "vtr::x509::der::writer"
    --require "vtr::http2::server_connection<"
    --require "vtr::http2::head_pairs<"
    --require "tls_identity_page" --forbid "vtr::tls::client<")
  set_tests_properties(hello_web_footprint_https PROPERTIES
    LABELS "footprint;build-target:hello_web" TIMEOUT 60)
  # web::h3{} (decision 0125 item 8): HTTP/3's connection, QPACK, QUIC's driver, the host's
  # HTTP/3 service and the Alt-Svc sets (hello_minimal_footprint_no_h3 and
  # hello_web_footprint_given_credentials hold programs without it to none of them).
  add_test(NAME hello_web_footprint_h3 COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web>
    --require "vtr::http3::server_connection::" --require "vtr::qpack::encoder"
    --require "vtr::quic::driver<" --require "web_host::h3_service<"
    --require "web_host::alt_svc::")
  set_tests_properties(hello_web_footprint_h3 PROPERTIES
    LABELS "footprint;build-target:hello_web" TIMEOUT 60)
  # web::event_log (decision 0108 item 23): the logger, its console and, on UEFI, the
  # display's sink.
  set(hello_log --require "vtr::log::console_sink<" --require "host_events<")
  if(VTR_FREESTANDING)
    # The images draw the log on the zoned display (web::zoned_display, hello.cpp's
    # display_look), whose times carry the clock's quality mark (decision 0108 A4).
    list(APPEND hello_log --require "vtr::canvas::zoned_sink::write")
  endif()
  add_test(NAME hello_web_footprint_event_log COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web> ${hello_log})
  set_tests_properties(hello_web_footprint_event_log PROPERTIES
    LABELS "footprint;build-target:hello_web" TIMEOUT 60)
  # The error page (decision 0105): the page and throw-trace's capture, the wraps of the
  # runtime's throw (web_footprint_unused holds a table without one to none of them). On
  # Linux the capture interposes on libstdc++.so's throw (decision 0107 item 7): libstdc++
  # stays a shared library, so the program defines none of its runtime.
  set(hello_shared_runtime "")
  if(NOT VTR_FREESTANDING)
    # Whole names: ASan's interceptors (___interceptor___cxa_rethrow_primary_exception)
    # contain them, and are not the runtime.
    set(hello_shared_runtime --require "__real___cxa_throw" --forbid "^__cxa_begin_catch$"
      --forbid "^__cxa_rethrow$")
  endif()
  add_test(NAME hello_web_footprint_error_page COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web>
    --require "write_error_page" --require "__wrap___cxa_throw"
    --require "__wrap___cxa_allocate_exception" --require "throw_trace::find"
    ${hello_shared_runtime})
  set_tests_properties(hello_web_footprint_error_page PROPERTIES
    LABELS "footprint;build-target:hello_web" TIMEOUT 60)
  if(VTR_FREESTANDING)
    # The image names its own frames (decision 0107 item 10): the embedded table's reader
    # and the table's symbol, and the table held to its budget (hello_minimal's gate holds
    # an image without the page to none of it).
    add_test(NAME hello_web_footprint_trace_names COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web>
      --require "__trace_names" --require "name_table::function_at"
      --require "vtr_image_line")
    set_tests_properties(hello_web_footprint_trace_names PROPERTIES
      LABELS "footprint;build-target:hello_web" TIMEOUT 60)
    # Per function, so that a function more does not trip it and a longer encoding or
    # name does: the table of 12-byte rows took 29.50 to 30.79 bytes a function as the
    # image grew from 1,584 to 2,618 functions; with rows of seven-bit numbers, 22.98 at
    # 2,652, and 25 leaves 1.6 times that spread.
    add_test(NAME hello_web_trace_names_size COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/image-builder/trace_names.py $<TARGET_FILE:hello_web>
      --check-size --max-bytes-per-function 25)
    set_tests_properties(hello_web_trace_names_size PROPERTIES
      LABELS "footprint;build-target:hello_web" TIMEOUT 60)
    # The image for KVM alone has nothing of the one that finds Hyper-V at boot
    # (platforms/hyperv-x86_64's hello_web_hyperv, decision 0208).
    add_test(NAME hello_web_footprint_no_hyperv COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web>
      --forbid "vtr::hyperv::" --forbid "hyperv_guest" --forbid "found_nic")
    set_tests_properties(hello_web_footprint_no_hyperv PROPERTIES
      LABELS "footprint;build-target:hello_web" TIMEOUT 60)
  endif()
  # web::ntp: the service, its pool and the clock (web_footprint_unused holds a program
  # without the option to none of them); on UEFI the RTC that seeds the clock too
  # (rtc_footprint_absent holds an image that does not call it to none of it).
  set(hello_rtc "")
  if(VTR_FREESTANDING)
    set(hello_rtc --require "rtc_seconds" --require "wall_clock::seed")
  endif()
  add_test(NAME hello_web_footprint_ntp COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web>
    --require "vtr::ntp::full_client<" --require "vtr::ntp::pool<" --require "ntp_service<"
    --require "wall_clock::now" --require "time_status_page" ${hello_rtc})
  set_tests_properties(hello_web_footprint_ntp PROPERTIES
    LABELS "footprint;build-target:hello_web" TIMEOUT 60)
  # web::stability (decision 0116 item 6): the NTP service over the stability record, its
  # hook, and the estimators' code.
  add_test(NAME hello_web_footprint_stability COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web>
    --require "clock_stability_record" --require "stability_of")
  set_tests_properties(hello_web_footprint_stability PROPERTIES
    LABELS "footprint;build-target:hello_web" TIMEOUT 60)
  # web::metrics (decision 0116 amendments A1 and A3): the host's hook that fills /metrics,
  # the handler's JSON writer for the document, the requests' counter on the served handler
  # and the list of pools the memory gauges read.
  add_test(NAME hello_web_footprint_metrics COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web>
    --require "::metrics_of" --require "server_metrics" --require "request_counter"
    --require "pool_registry")
  set_tests_properties(hello_web_footprint_metrics PROPERTIES
    LABELS "footprint;build-target:hello_web" TIMEOUT 60)
  # web::live_log (decision 0116 amendment A2): the feed's sink and the /log stream.
  add_test(NAME hello_web_footprint_live_log COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web>
    --require "log_feed_sink<" --require "log_stream")
  set_tests_properties(hello_web_footprint_live_log PROPERTIES
    LABELS "footprint;build-target:hello_web" TIMEOUT 60)
  # web::mdns and web::ipv6: the UEFI image links the responder, the IPv6 half of the
  # stack (netstack's list, netstack_ipv6_linked shows its names match), the DHCPv6
  # client and the part that watches the addresses; the Linux host links the responder and
  # its own part (host_mdns.hpp) and, as its OS owns the IPv6 addresses, none of the rest.
  get_property(hello_ipv6_symbols GLOBAL PROPERTY VTR_NETSTACK_IPV6_SYMBOLS)
  if(VTR_FREESTANDING)
    set(hello_mdns_ipv6 --require "vtr::mdns::responder<" --require "native_mdns<"
      --require "vtr::dhcp6::client<" --require "native_ipv6<")
    set(hello_ipv6_check --require)
  else()
    set(hello_mdns_ipv6 --require "vtr::mdns::responder<" --require "linux_host::mdns_part<"
      --forbid "native_mdns" --forbid "vtr::dhcp6::" --forbid "native_ipv6")
    set(hello_ipv6_check --forbid)
  endif()
  foreach(s IN LISTS hello_ipv6_symbols)
    list(APPEND hello_mdns_ipv6 ${hello_ipv6_check} ${s})
  endforeach()
  add_test(NAME hello_web_footprint_mdns_ipv6 COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web>
    ${hello_mdns_ipv6})
  set_tests_properties(hello_web_footprint_mdns_ipv6 PROPERTIES
    LABELS "footprint;build-target:hello_web" TIMEOUT 60)
  # web::link_local (decision 0112): the UEFI image links the agent, its part and the ARP
  # rewrite; the Linux host, whose OS owns the addresses, links none of them
  # (hello_minimal_footprint_no_link_local holds a program without the option to none).
  if(VTR_FREESTANDING)
    set(hello_link_local --require "vtr::linklocal::agent<" --require "native_link_local::run"
      --require "broadcast_link_local_arp")
  else()
    set(hello_link_local --forbid "vtr::linklocal::" --forbid "native_link_local")
  endif()
  add_test(NAME hello_web_footprint_link_local COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web> ${hello_link_local})
  set_tests_properties(hello_web_footprint_link_local PROPERTIES
    LABELS "footprint;build-target:hello_web" TIMEOUT 60)
  # web-json (decision 0110): the media type check and the problem details of a body the
  # binding refuses (hello_minimal_footprint_no_json holds a program without it to none).
  add_test(NAME hello_web_footprint_json COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web>
    --require "json_detail::is_json_media_type" --require "json_detail::write_problem")
  set_tests_properties(hello_web_footprint_json PROPERTIES
    LABELS "footprint;build-target:hello_web" TIMEOUT 60)
endif()

if(VTR_FREESTANDING AND TARGET hello_web AND VTR_BUILD_TESTS)
  # The image in a network namespace: dnsmasq's lease and DNS, the routes, /now's 503 then
  # the time from chronyd named pool.ntp.org through the lease's DNS server, /ntp, the
  # holdover (77, skipped, without chronyd); the boot time is printed. hello.cpp passes
  # web::error_page, web::https, web::h2, web::mdns and web::ipv6: the error page; the
  # self-signed certificate the image made, its printed fingerprint and pin, curl over
  # HTTP/1.1 and HTTP/2 pinning the key, /cert, every route over HTTPS on 443 too; the
  # address found as vtr.local, _http._tcp and _https._tcp by DNS-SD; and dnsmasq's RAs and
  # stateless DHCPv6 (curl -6 to the SLAAC address over HTTP and HTTPS, the leaf naming it,
  # the name's AAAA records, the pool's source over IPv6). On a display (q35's VGA at
  # 1280x800; AArch64's ramfb, 800x600 from AAVMF) the event log's screendump is checked
  # against the console's log lines. Last, after 3 s idle, /metrics' memory gauges, each
  # host and service pool printed (--memory).
  if(VTR_UEFI_ARCH STREQUAL "x86_64")
    set(hello_display VGA,xres=1280,yres=800)
  else()
    set(hello_display ramfb)
  endif()
  add_test(NAME hello_web_qemu COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_qemu_test.py
    $<TARGET_FILE_DIR:hello_web>/hello_web.img --arch ${VTR_UEFI_ARCH} --display ${hello_display}
    --error-page ${hello_async_frames} --image-https --https --h3 --mdns vtr --ipv6 --memory)
  set_tests_properties(hello_web_qemu PROPERTIES
    LABELS "netns;qemu;build-target:hello_web" TIMEOUT 120 SKIP_RETURN_CODE 77)
  # web::link_local on the image (tests/link_local_qemu_test.py): no DHCP server, so a
  # 169.254/16 address, vtr.local and GET / on it; then dnsmasq, whose offer the image
  # takes by the BROADCAST flag, the link-local address given up for the lease (console
  # and event log).
  add_test(NAME hello_web_link_local_qemu COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/link_local_qemu_test.py
    $<TARGET_FILE_DIR:hello_web>/hello_web.img --arch ${VTR_UEFI_ARCH})
  set_tests_properties(hello_web_link_local_qemu PROPERTIES
    LABELS "netns;qemu;build-target:hello_web" TIMEOUT 120)
  # An mDNS conflict (RFC 6762 9; tests/mdns_rival.py): another responder holds vtr.local's
  # A record first, so once leased the image takes vtr-2.local; a client resolves it by
  # mDNS and verifies the reissued leaf by that name (SNI), the old name refused.
  add_test(NAME hello_web_qemu_mdns_conflict COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_qemu_test.py
    $<TARGET_FILE_DIR:hello_web>/hello_web.img --arch ${VTR_UEFI_ARCH} --https --mdns vtr
    --image-https --mdns-conflict)
  set_tests_properties(hello_web_qemu_mdns_conflict PROPERTIES
    LABELS "netns;qemu;build-target:hello_web" TIMEOUT 120 SKIP_RETURN_CODE 77)
  # tools/run.py's serve mode on this application (QEMU's user-mode network).
  if(VTR_UEFI_ARCH STREQUAL "x86_64")
    # The event log's paced console (tests/serial_stall_qemu_test.py): with the serial
    # port's reader stopped, requests are answered as fast as with it running. x86-64 only:
    # QEMU's 16550 holds THRE clear while its output cannot be written, but its PL011
    # blocks the guest's whole CPU thread in the write (hw/char/pl011.c).
    add_test(NAME hello_web_serial_stall_qemu COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/serial_stall_qemu_test.py
      $<TARGET_FILE_DIR:hello_web>/hello_web.img)
    set_tests_properties(hello_web_serial_stall_qemu PROPERTIES
      LABELS "netns;qemu;build-target:hello_web" TIMEOUT 60)
    # No time at all: an RTC the clock refuses (2000) and no DHCP server until /now has
    # answered 503 at the link-local address and logged it, on the console and the display
    # (the screendump the grid the console draws, the 503's line on it); then the lease and
    # NTP's time.
    add_test(NAME hello_web_qemu_no_rtc COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_qemu_test.py
      $<TARGET_FILE_DIR:hello_web>/hello_web.img --arch ${VTR_UEFI_ARCH} --mdns vtr
      --rtc 2000-01-01 --display ${hello_display})
    set_tests_properties(hello_web_qemu_no_rtc PROPERTIES
      LABELS "netns;qemu;build-target:hello_web" TIMEOUT 60 SKIP_RETURN_CODE 77)
    # The lease names no DNS server: the routes, then /now's time from chronyd over IPv6,
    # the pool found through DHCPv6's DNS server alone.
    add_test(NAME hello_web_qemu_dns6 COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_qemu_test.py
      $<TARGET_FILE_DIR:hello_web>/hello_web.img --arch ${VTR_UEFI_ARCH} --mdns vtr --ipv6
      --image-https --dns6-only)
    set_tests_properties(hello_web_qemu_dns6 PROPERTIES
      LABELS "netns;qemu;build-target:hello_web" TIMEOUT 60 SKIP_RETURN_CODE 77)
    # Each UEFI DNS hook alone: DHCPv6's server only after the lease is bound (the IPv6
    # hook), and an IPv4-only lab (the address hook).
    add_test(NAME hello_web_qemu_dns6_late COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_qemu_test.py
      $<TARGET_FILE_DIR:hello_web>/hello_web.img --arch ${VTR_UEFI_ARCH} --mdns vtr --ipv6
      --image-https --dns6-late)
    add_test(NAME hello_web_qemu_dns4 COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_qemu_test.py
      $<TARGET_FILE_DIR:hello_web>/hello_web.img --arch ${VTR_UEFI_ARCH} --mdns vtr
      --image-https --dns4-only)
    # No IPv4 lease (dnsmasq ignores DHCPv4): the scan code holds the SLAAC address, read back
    # from a screendump, not the 169.254/16 address web::link_local binds.
    add_test(NAME hello_web_qemu_ipv6_code COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_qemu_test.py
      $<TARGET_FILE_DIR:hello_web>/hello_web.img --arch ${VTR_UEFI_ARCH} --mdns vtr --ipv6
      --display ${hello_display} --ipv6-code)
    set_tests_properties(hello_web_qemu_dns6_late hello_web_qemu_dns4 hello_web_qemu_ipv6_code
      PROPERTIES LABELS "netns;qemu;build-target:hello_web" TIMEOUT 60 SKIP_RETURN_CODE 77)
    add_test(NAME hello_web_serve_uefi COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/tests/run_serve.py --app hello-web --expect "Hello from vtr!"
      --host uefi-x86_64 --build-dir ${CMAKE_BINARY_DIR})
    set_tests_properties(hello_web_serve_uefi PROPERTIES
      LABELS "qemu;build-target:hello_web" TIMEOUT 60)
  endif()
endif()
