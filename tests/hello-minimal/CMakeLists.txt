# hello_minimal (minimal.cpp): hello.cpp's plain routes with no host option, on the Linux
# and UEFI web hosts (decision 0108 item 31). Its footprint gates prove that an application
# that asks for none of examples/hello-web's parts links none of their code, one gate per
# part: hello_minimal_footprint_no_<part>. A part that lands in hello.cpp adds its gate here
# in the same commit; hello_web's own gates require what it selects.
include(${VTR_ROOT}/cmake/vtr-app.cmake)
vtr_app(NAME hello_minimal SOURCES minimal.cpp HOSTS linux uefi)
# hello_sourceless (sourceless.cpp): the error page compiled without source lines.
vtr_app(NAME hello_sourceless SOURCES sourceless.cpp HOSTS linux uefi TRACES)

if(VTR_BUILD_TESTS AND TARGET hello_sourceless)
  # web::error_page_without_source (decision 0105): not the page that shows source lines, nor
  # the line table's reader of them.
  add_test(NAME hello_sourceless_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_sourceless>
    --require "write_error_page<false>" --forbid "write_error_page<true>"
    --require "line_table::place_at" --forbid "source_at")
  set(sourceless $<TARGET_FILE:hello_sourceless>)
  if(VTR_FREESTANDING)
    set(sourceless $<TARGET_FILE_DIR:hello_sourceless>/hello_sourceless.efi) # it has the table
  endif()
  add_test(NAME hello_sourceless_no_source COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/no_source_test.py ${sourceless})
  set_tests_properties(hello_sourceless_footprint hello_sourceless_no_source PROPERTIES
    LABELS "footprint;build-target:hello_sourceless" TIMEOUT 60)
endif()

# hello_inlined (inlined.cpp): handlers that throw and are not marked noinline, on the error
# page of the process and of the image.
vtr_app(NAME hello_inlined SOURCES inlined.cpp HOSTS linux uefi TRACES)
if(VTR_BUILD_TESTS AND TARGET hello_inlined)
  if(VTR_FREESTANDING)
    add_test(NAME hello_inlined_qemu COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/inlined_test.py
      $<TARGET_FILE_DIR:hello_inlined>/hello_inlined.img --arch ${VTR_UEFI_ARCH})
    set_tests_properties(hello_inlined_qemu PROPERTIES
      LABELS "netns;qemu;build-target:hello_inlined" TIMEOUT 60)
  elseif(VTR_URING_RUNS)
    add_test(NAME hello_inlined_linux COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/inlined_test.py $<TARGET_FILE:hello_inlined>)
    set_tests_properties(hello_inlined_linux PROPERTIES
      LABELS "netns;build-target:hello_inlined" TIMEOUT 60)
  endif()
endif()

if(VTR_BUILD_TESTS AND TARGET hello_minimal)
  # web::https (decision 0103): no TLS, cryptography, DRBG, HTTPS server or its budget.
  set(minimal_no_tls --forbid "vtr::tls::" --forbid "vtr::crypto::" --forbid "hmac_drbg"
    --forbid "https_server" --forbid "connection_budget")
  # web::https{} without credentials (decision 0108 items 18 and 19): no X.509 writer and no
  # self-signed certificate.
  set(minimal_no_x509_writer --forbid "vtr::x509::" --forbid "self_signed")
  # web::h2 (decision 0108 item 14): no HTTP/2 (its HPACK included).
  set(minimal_no_h2 --forbid "vtr::http2::" --forbid "h1_h2")
  # web::h3 (decision 0125 item 8): no HTTP/3, QPACK or QUIC, no host side or Alt-Svc.
  set(minimal_no_h3 --forbid "vtr::http3::" --forbid "vtr::qpack::" --forbid "vtr::quic::"
    --forbid "h3_service" --forbid "h3_side" --forbid "alt_svc" --forbid "announced_handler")
  # web::mdns (decision 0104): no responder, and on Linux no part or interface watch.
  set(minimal_no_mdns --forbid "vtr::mdns::" --forbid "native_mdns" --forbid "mdns_part"
    --forbid "link_went_down" --forbid "open_route_events")
  # web::ipv6 (decision 0108 item 29): no DHCPv6 client, no address watch and none of the
  # stack's IPv6 (netstack's list of its out-of-line names).
  get_property(minimal_ipv6_symbols GLOBAL PROPERTY VTR_NETSTACK_IPV6_SYMBOLS)
  set(minimal_no_ipv6 --forbid "vtr::dhcp6::" --forbid "native_ipv6")
  foreach(s IN LISTS minimal_ipv6_symbols)
    list(APPEND minimal_no_ipv6 --forbid ${s})
  endforeach()
  # web::link_local (decision 0112): no agent or engine, no part, no ARP rewrite.
  set(minimal_no_link_local --forbid "vtr::linklocal::" --forbid "native_link_local")
  # web::ntp (decision 0108 items 8 to 12): no NTP client or pool, no wall clock, no status
  # page, and on UEFI no RTC read that seeds the clock; nor web::stability's record
  # (decision 0116 item 6); nor, without web::stability and web::metrics, the host view or
  # the metrics hook or the requests' counter (amendment A1), or the list of pools the
  # memory gauges read (amendment A3); nor web::live_log's feed and stream (amendment A2).
  set(minimal_no_ntp --forbid "vtr::ntp::" --forbid "ntp_service" --forbid "wall_clock"
    --forbid "time_status_page" --forbid "rtc_seconds" --forbid "clock_stability"
    --forbid "host_view" --forbid "metrics_of" --forbid "server_metrics"
    --forbid "request_counter" --forbid "pool_registry" --forbid "list_pools"
    --forbid "log_feed" --forbid "log_stream")
  # web::event_log (decision 0108 item 23): no logger, sink or host events; the parts report
  # to web_host::no_reports, whose calls are empty (no events_reports).
  set(minimal_no_log --forbid "vtr::log::" --forbid "host_events" --forbid "logged_handler"
    --forbid "events_reports")
  # vtr_app's DISPLAY (decision 0108 item 25): no text grid, font or display entry.
  set(minimal_no_display --forbid "vtr::text_grid::" --forbid "vtr_display_efi_main"
    --forbid "log_sink")
  # web::error_page (decision 0105): no wrap of the runtime's throw and none of the capture;
  # vtr::raise's size is core_raise_footprint's; of throw-trace only the name table's reader,
  # which every UEFI image's panic uses (hello_minimal_footprint_trace_names), and on UEFI
  # none of the page's symbols (image_symbols). On Linux none of the appended table's reader
  # (hosted_symbols, appended_names) and no table after the link.
  set(minimal_no_trace --forbid "__wrap___cxa_" --forbid "__real___cxa_"
    --forbid "throw_trace::(?!name_table::)" --forbid "write_error_page"
    --forbid "image_symbols" --forbid "hosted_symbols" --forbid "appended_names")
  # web::test_services: no discard, chargen or segmentation pool, and on Linux no part.
  set(minimal_no_test_services --forbid "serve_bulk" --forbid "bulk_session"
    --forbid "native_test_services" --forbid "tso_pool" --forbid "test_services_part")
  # A table that takes no web::fetcher (and no web::ntp): no resolver, connector or HTTP
  # client.
  set(minimal_no_fetch --forbid "basic_fetcher" --forbid "fetcher_for" --forbid "vtr::dns::"
    --forbid "lease_resolver" --forbid "vtr::http::client<")
  # web-json (decision 0110): no JSON reader or writer, no body binding, no problem details;
  # and no pulled body (http's body_reader and body_stream).
  set(minimal_no_json --forbid "vtr::json::" --forbid "json_detail" --forbid "body_parameter"
    --forbid "body_writer" --forbid "body_reader" --forbid "body_stream")
  foreach(part tls x509_writer h2 h3 mdns ipv6 link_local ntp log display trace test_services fetch json)
    add_test(NAME hello_minimal_footprint_no_${part} COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_minimal>
      ${minimal_no_${part}})
    set_tests_properties(hello_minimal_footprint_no_${part} PROPERTIES
      LABELS "footprint;build-target:hello_minimal" TIMEOUT 60)
  endforeach()
  # The name table by default (decision 0107 item 10): the image's panic names its frames
  # (uefi-common's frame_names.cpp), so the image refers to __trace_names and carries the
  # table. Its absence where an image turns it off: x86_64-uefi's fault_demo_footprint_no_names.
  if(VTR_FREESTANDING)
    add_test(NAME hello_minimal_footprint_trace_names COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:hello_minimal>
      --require "^vtr_frame_name$" --require "^__trace_names$" --require "name_table::function_at")
    set_tests_properties(hello_minimal_footprint_trace_names PROPERTIES
      LABELS "footprint;build-target:hello_minimal" TIMEOUT 60)
  endif()
endif()
