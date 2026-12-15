# hello-web: the one-screen REST hello world (hello.cpp) on every web host
# (platforms/web-host): a Linux process on io_uring, a UEFI image, and its simulated twin.
include(${VTR_ROOT}/cmake/vtr-app.cmake)
# TRACES: hello.cpp passes web::error_page, which shows the trace of every throw (the
# capture linked on every host) and names its functions (exported symbols on Linux).
# EVENT_LOG and DISPLAY: hello.cpp passes web::event_log (decision 0108 item 25): the log's
# components, and on UEFI the display's entry, so the log shows on the screen too.
# mdns and dhcp6: hello.cpp passes web::mdns and web::ipv6 (decision 0108 items 29 and 30),
# served on UEFI and in the twin; the Linux host accepts both and says it serves neither.
vtr_app(NAME hello_web SOURCES hello.cpp DEPS mdns dhcp6 TRACES EVENT_LOG DISPLAY)

if(TARGET hello_web_sim)
  # The twin: hello.cpp on the simulated host, with DNS, an upstream and link faults; and
  # (twin_ipv6.cpp) on a dual-stack and an IPv6-only segment with a router and DHCPv6.
  vtr_test(NAME hello_web_twin SOURCES sim/twin_test.cpp sim/twin_ipv6.cpp LABELS "sim"
    DEPS web dns netstack simulation executor pools dhcp6 mdns)
  if(TARGET hello_web_twin)
    target_link_libraries(hello_web_twin PRIVATE hello_web_sim)
    # Exported symbols: the error page's trace names hello.cpp's functions (decision 0105).
    set_target_properties(hello_web_twin PROPERTIES ENABLE_EXPORTS ON)
  endif()
endif()

# hello.cpp's table on HTTP and HTTPS (https/hello_https.cpp: web::https{} and web::h2{}
# arguments to run, decisions 0103 and 0108), on every host as hello_web is: HTTP/1.1 and
# HTTP/2 over TLS on a self-signed certificate the host makes at start, and /cert.
# EVENT_LOG for hello.cpp's include of <vtr/web/log.hpp>: this file's run passes no
# web::event_log, so it links none of the log (hello_web_https_footprint); mdns and dhcp6 for
# its includes of <vtr/web/mdns.hpp> and <vtr/web/ipv6.hpp>, whose options it does not pass
# (none of either is linked: the same gate).
vtr_app(NAME hello_web_https SOURCES https/hello_https.cpp DEPS tls tls-stream crypto x509 random
  telemetry http2 mdns dhcp6 EVENT_LOG)
if(TARGET hello_web_https_sim)
  # The twin: both schemes and both versions from one router, the self-signed leaf checked
  # by the client (its names, its pin against /cert), link faults.
  vtr_test(NAME hello_web_https_twin SOURCES sim/https_twin_test.cpp LABELS "sim"
    DEPS web dns netstack simulation executor pools tls tls-stream crypto x509 random http2)
  if(TARGET hello_web_https_twin)
    target_link_libraries(hello_web_https_twin PRIVATE hello_web_https_sim)
  endif()
endif()

# hello.cpp's table found as vtr.local (mdns/hello_mdns.cpp: a web::mdns argument to run,
# decision 0104), on the UEFI host and in the twin (the Linux host has no mDNS part yet).
# dhcp6 for hello.cpp's include of <vtr/web/ipv6.hpp>; it does not pass web::ipv6, and links
# none of it (hello_web_mdns_footprint).
vtr_app(NAME hello_web_mdns SOURCES mdns/hello_mdns.cpp DEPS mdns dhcp6 HOSTS sim uefi EVENT_LOG)
if(TARGET hello_web_mdns_sim)
  # The twin: vtr.local resolved by a legacy unicast query, then the greeting; link faults.
  vtr_test(NAME hello_web_mdns_twin SOURCES sim/mdns_twin_test.cpp LABELS "sim"
    DEPS web dns mdns netstack simulation executor pools)
  if(TARGET hello_web_mdns_twin)
    target_link_libraries(hello_web_mdns_twin PRIVATE hello_web_mdns_sim)
  endif()
endif()

# A test program (tests/events_app.cpp): the hosts' wiring hello.cpp does not reach, on the
# Linux and simulated hosts. An awaited route and a fetch, web::https and web::event_log,
# no web::ntp.
vtr_app(NAME hello_web_events SOURCES tests/events_app.cpp DEPS tls tls-stream crypto x509 random
  telemetry HOSTS linux sim EVENT_LOG)
if(TARGET hello_web_events_sim)
  # The twin: the awaited answers and throws, the fetcher's lookups and the TLS handshakes
  # in the event log.
  vtr_test(NAME hello_web_events_twin SOURCES sim/events_twin_test.cpp LABELS "sim"
    DEPS web dns netstack simulation executor pools tls tls-stream crypto x509 random log)
  if(TARGET hello_web_events_twin)
    target_link_libraries(hello_web_events_twin PRIVATE hello_web_events_sim)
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
endif()

if(NOT VTR_FREESTANDING AND VTR_BUILD_TESTS AND VTR_URING_RUNS)
  # The Linux host's processes in a network namespace: /now and /ntp from chronyd named
  # pool.ntp.org (77, skipped, without chronyd), the routes over HTTP (and HTTPS on
  # --https-port), and SIGTERM's clean exit.
  foreach(app hello_web hello_web_https)
    if(TARGET ${app})
      set(tls_args "")
      if(app STREQUAL "hello_web_https")
        set(tls_args --https) # the self-signed certificate, checked by its printed pin
      else()
        set(tls_args --event-log) # hello.cpp passes web::event_log: stderr's log checked
      endif()
      add_test(NAME ${app}_linux COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_linux_test.py $<TARGET_FILE:${app}> ${tls_args})
      set_tests_properties(${app}_linux PROPERTIES LABELS "netns;build-target:${app}" TIMEOUT 60
        SKIP_RETURN_CODE 77)
    endif()
  endforeach()
endif()

if(VTR_BUILD_TESTS AND (TARGET hello_web OR TARGET hello_web_https))
  # Pay-for-use, one gate per host option (decision 0104): an application that does not
  # ask for HTTPS links no TLS, X.509, DRBG or cryptographic code and no HTTPS server; one
  # that does not ask for mDNS no responder; one that does not ask for the test services no
  # discard, chargen or segmentation pool. The ones that ask link what they asked for alone.
  set(hello_no_tls --forbid "vtr::tls::" --forbid "vtr::x509::" --forbid "vtr::crypto::"
    --forbid "hmac_drbg" --forbid "https_server" --forbid "connection_budget"
    --forbid "self_signed")
  # web::h2 (decision 0108 item 14): hello_web_https asks for it; the others link no HTTP/2.
  set(hello_no_h2 --forbid "vtr::http2::" --forbid "h1_h2")
  set(hello_no_mdns --forbid "vtr::mdns::" --forbid "native_mdns")
  # web::ipv6: one that does not ask for it links no DHCPv6 client, no address watch and
  # none of the stack's IPv6 (netstack's list of its out-of-line names).
  get_property(hello_ipv6_symbols GLOBAL PROPERTY VTR_NETSTACK_IPV6_SYMBOLS)
  set(hello_no_ipv6 --forbid "vtr::dhcp6::" --forbid "native_ipv6")
  foreach(s IN LISTS hello_ipv6_symbols)
    list(APPEND hello_no_ipv6 --forbid ${s})
  endforeach()
  set(hello_no_test_services --forbid "serve_bulk" --forbid "bulk_session"
    --forbid "native_test_services" --forbid "tso_pool")
  # web::event_log (decision 0108 item 23): hello_web asks for it and links the logger, its
  # console and, on UEFI, the display's sink; hello_web_https and _mdns don't and link none,
  # and their parts report to web_host::no_reports, whose calls are empty (no
  # events_reports anywhere).
  set(hello_no_log --forbid "vtr::log::" --forbid "vtr::text_grid::" --forbid "host_events"
    --forbid "logged_handler" --forbid "events_reports")
  set(hello_log --require "vtr::log::console_sink<" --require "host_events<")
  if(VTR_FREESTANDING)
    list(APPEND hello_log --require "vtr::text_grid::log_sink::write")
  endif()
  # The error page (decision 0105): hello_web passes web::error_page and links the page and
  # throw-trace's capture, the wraps of the runtime's throw (web_footprint_unused holds a
  # table without one to none of them). hello_web_https and _mdns include hello.cpp with its
  # app_main renamed and never called: they link none of it (hello_web_footprint_no_trace).
  if(TARGET hello_web)
    # On Linux the capture interposes on libstdc++.so's throw (decision 0107 item 7):
    # libstdc++ stays a shared library, so the program defines none of its runtime.
    set(hello_shared_runtime "")
    if(NOT VTR_FREESTANDING)
      set(hello_shared_runtime --require "__real___cxa_throw" --forbid "__cxa_begin_catch"
        --forbid "__cxa_rethrow")
    endif()
    add_test(NAME hello_web_footprint_error_page COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web>
      --require "write_error_page" --require "__wrap___cxa_throw"
      --require "__wrap___cxa_allocate_exception" --require "throw_trace::find"
      ${hello_shared_runtime})
    set_tests_properties(hello_web_footprint_error_page PROPERTIES
      LABELS "footprint;build-target:hello_web" TIMEOUT 60)
    # web::ntp: the service, its pool and the clock are linked (web_footprint_unused holds a
    # program without the option to none of them); on UEFI the RTC that seeds the clock too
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
    # web::mdns and web::ipv6: the UEFI image links the responder, the IPv6 half of the
    # stack (netstack's list, netstack_ipv6_linked shows its names match), the DHCPv6
    # client and the part that watches the addresses; the Linux host, which serves neither,
    # links none of them (hello_web_footprint_no_mdns, _no_ipv6).
    if(VTR_FREESTANDING)
      set(hello_ipv6 --require "vtr::dhcp6::client<" --require "native_ipv6<")
      foreach(s IN LISTS hello_ipv6_symbols)
        list(APPEND hello_ipv6 --require ${s})
      endforeach()
      add_test(NAME hello_web_footprint_mdns_ipv6 COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web>
        --require "vtr::mdns::responder<" --require "native_mdns<" ${hello_ipv6})
      set_tests_properties(hello_web_footprint_mdns_ipv6 PROPERTIES
        LABELS "footprint;build-target:hello_web" TIMEOUT 60)
      set(hello_web_absent tls h2 test_services)
    else()
      set(hello_web_absent tls h2 mdns ipv6 test_services)
    endif()
    foreach(option IN LISTS hello_web_absent)
      add_test(NAME hello_web_footprint_no_${option} COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web>
        ${hello_no_${option}})
      set_tests_properties(hello_web_footprint_no_${option} PROPERTIES
        LABELS "footprint;build-target:hello_web" TIMEOUT 60)
    endforeach()
    add_test(NAME hello_web_footprint_event_log COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web> ${hello_log})
    set_tests_properties(hello_web_footprint_event_log PROPERTIES
      LABELS "footprint;build-target:hello_web" TIMEOUT 60)
  endif()
  if(TARGET hello_web_mdns)
    add_test(NAME hello_web_mdns_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web_mdns>
      --require "vtr::mdns::responder<" --require "native_mdns<" ${hello_no_tls} ${hello_no_h2}
      ${hello_no_test_services} ${hello_no_log} ${hello_no_ipv6})
    set_tests_properties(hello_web_mdns_footprint PROPERTIES
      LABELS "footprint;build-target:hello_web_mdns" TIMEOUT 60)
  endif()
  if(TARGET hello_web_https)
    add_test(NAME hello_web_https_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web_https>
      --require "vtr::tls::server<" --require "web_host::https_server<" --require "hmac_drbg"
      --require "vtr::http2::" --require "self_signed::issue"
      --forbid "vtr::tls::client<" ${hello_no_log} ${hello_no_mdns} ${hello_no_ipv6})
    set_tests_properties(hello_web_https_footprint PROPERTIES
      LABELS "footprint;build-target:hello_web_https" TIMEOUT 60)
    # A program that does not ask for traces has no wrap of the runtime's throw and none of
    # the capture (decision 0105); vtr::raise's size is core_raise_footprint's.
    add_test(NAME hello_web_footprint_no_trace COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_web_https>
      --forbid "__wrap___cxa_" --forbid "__real___cxa_" --forbid "throw_trace"
      --forbid "write_error_page")
    set_tests_properties(hello_web_footprint_no_trace PROPERTIES
      LABELS "footprint;build-target:hello_web_https" TIMEOUT 60)
  endif()
endif()

if(VTR_FREESTANDING AND TARGET hello_web AND VTR_BUILD_TESTS)
  # The image in a network namespace: dnsmasq's lease and DNS, the routes, /now's 503 then
  # the time from chronyd named pool.ntp.org through the lease's DNS server, /ntp, the
  # holdover (77, skipped, without chronyd); the boot time is printed. hello.cpp passes
  # web::error_page, web::mdns and web::ipv6: the error page, the address found as
  # vtr.local, and dnsmasq's RAs and stateless DHCPv6 (curl -6 to the SLAAC address, the
  # name's AAAA records, the pool's source over IPv6). On a display (q35's
  # VGA at 1280x800; AArch64's ramfb, 800x600 from AAVMF) the event log's screendump is
  # checked against the console's log lines.
  if(VTR_UEFI_ARCH STREQUAL "x86_64")
    set(hello_display VGA,xres=1280,yres=800)
  else()
    set(hello_display ramfb)
  endif()
  add_test(NAME hello_web_qemu COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_qemu_test.py
    $<TARGET_FILE_DIR:hello_web>/hello_web.img --arch ${VTR_UEFI_ARCH} --display ${hello_display}
    --error-page --mdns vtr --ipv6)
  set_tests_properties(hello_web_qemu PROPERTIES
    LABELS "netns;qemu;build-target:hello_web" TIMEOUT 120 SKIP_RETURN_CODE 77)
  # The same on hello_web_https, and every route over HTTPS on 443 too: the self-signed
  # certificate the image made, its printed fingerprint and pin, curl over HTTP/1.1 and
  # HTTP/2 pinning the key.
  if(TARGET hello_web_https)
    add_test(NAME hello_web_https_qemu COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_qemu_test.py
      $<TARGET_FILE_DIR:hello_web_https>/hello_web_https.img --arch ${VTR_UEFI_ARCH} --https)
    set_tests_properties(hello_web_https_qemu PROPERTIES
      LABELS "netns;qemu;build-target:hello_web_https" TIMEOUT 120 SKIP_RETURN_CODE 77)
  endif()
  # The same on hello_web_mdns, its address found by resolving vtr.local with mDNS.
  if(TARGET hello_web_mdns)
    add_test(NAME hello_web_mdns_qemu COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/hello_qemu_test.py
      $<TARGET_FILE_DIR:hello_web_mdns>/hello_web_mdns.img --arch ${VTR_UEFI_ARCH} --mdns vtr)
    set_tests_properties(hello_web_mdns_qemu PROPERTIES
      LABELS "netns;qemu;build-target:hello_web_mdns" TIMEOUT 120 SKIP_RETURN_CODE 77)
  endif()
  # tools/run.py's serve mode on this application (QEMU's user-mode network).
  if(VTR_UEFI_ARCH STREQUAL "x86_64")
    add_test(NAME hello_web_serve_uefi COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/tests/run_serve.py --app hello-web --expect "Hello from vtr!"
      --host uefi-x86_64 --build-dir ${CMAKE_BINARY_DIR})
    set_tests_properties(hello_web_serve_uefi PROPERTIES
      LABELS "qemu;build-target:hello_web" TIMEOUT 60)
  endif()
endif()
