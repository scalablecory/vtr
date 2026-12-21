# The simulated twins of the virtio-net images (m1_sim, and m1_sim_https for the TLS
# builds) and of the Raspberry Pi images; the Intel and GEM twins are in intel.cmake and
# kernel.cmake.
if(VTR_FREESTANDING)
  return()
endif()
# The simulated twin: the same app on the native stack and virtio driver over the
# simulator. m1_sim and m1_sim_<row> run the link fault matrix in every preset; the
# seven-day run (m1_sim_week, label "long") takes about 12 s optimized and minutes in debug
# and sanitizer builds, so CI runs it in the linux-clang stage (tools/ci.sh).
vtr_test(NAME m1_sim SOURCES ${m1_sim_sources} ARGS "m1-sim fault matrix: clean link" LABELS "m1;sim"
  DEPS ${web_app_deps} dhcp netstack virtio simulation random TIMEOUT 120)
if(TARGET m1_sim)
  target_include_directories(m1_sim PRIVATE ${VTR_ROOT}/hal/virtio/tests)
  m1_sim_fault_rows(m1_sim m1-sim 120 ${m1_fault_rows})
  # The scenarios' sizes fit the tiers (CLAUDE.md): alone, each takes 22 s at most on
  # linux-gcc and, at a smaller size (sim/host.hpp, `sanitized`), 44 s at most on linux-asan
  # (load 4 to 5); beside the rest of the module at -j8 and load 15, up to about a minute.
  # The timeouts are two to three times that.
  add_test(NAME m1_sim_exhaustion COMMAND m1_sim "resource exhaustion")
  m1_sim_props(m1_sim_exhaustion "m1;sim" 150)
  # One test per resource.
  m1_sim_shortages(m1_sim m1_sim 120 ${m1_shortages})
  add_test(NAME m1_sim_accept COMMAND m1_sim "failing bulk accept")
  m1_sim_props(m1_sim_accept "m1;sim" 60)
  add_test(NAME m1_sim_bulk_idle COMMAND m1_sim "after the idle timeout")
  m1_sim_props(m1_sim_bulk_idle "m1;sim" 120)
  add_test(NAME m1_sim_stats COMMAND m1_sim "/stats")
  m1_sim_props(m1_sim_stats "m1;sim" 120)
  # The app's route table and front: each method's and path's answer, and the count.
  add_test(NAME m1_sim_routes COMMAND m1_sim "the routes and their refusals")
  m1_sim_props(m1_sim_routes "m1;sim" 60)
  add_test(NAME m1_sim_week COMMAND m1_sim "seven virtual days")
  m1_sim_props(m1_sim_week "m1;sim;long" 1800)
  add_test(NAME m1_sim_idle COMMAND m1_sim "an idle app wakes")
  m1_sim_props(m1_sim_idle "m1;sim" 60)
  m1_sim_port_failure(m1_sim)
endif()
# The app whose connections wait for their buffers (decision 0123), as web_app_linux's do:
# the clean fault row, and each buffer pool kept empty past the waits' deadlines.
vtr_test(NAME m1_sim_waits SOURCES ${m1_sim_sources} ARGS "m1-sim fault matrix: clean link"
  LABELS "m1;sim" DEPS ${web_app_deps} dhcp netstack virtio simulation random TIMEOUT 120)
if(TARGET m1_sim_waits)
  target_include_directories(m1_sim_waits PRIVATE ${VTR_ROOT}/hal/virtio/tests)
  target_compile_definitions(m1_sim_waits PRIVATE VTR_WEB_APP_SIM_WAITS)
  m1_sim_fault_rows(m1_sim_waits m1-sim 120 "every fault")
  m1_sim_shortages(m1_sim_waits m1_sim_waits 120 "connection buffer" "response buffer")
endif()
# The TLS build's twin (here, beside m1_sim, as both use the virtio model): the same app
# serving HTTP on 80 and HTTPS on 443 under one budget, 40 HTTPS clients beside the 1,000
# plain ones through the link fault matrix (one test per row); then a flood on each port in
# turn while the other's clients are served.
vtr_test(NAME m1_sim_https SOURCES ${m1_sim_sources} sim/https.cpp
  ARGS "m1-sim https fault matrix: clean link" LABELS "m1;sim"
  DEPS ${web_app_deps} dhcp netstack virtio simulation random tls tls-stream TIMEOUT 120)
if(TARGET m1_sim_https)
  # The HTTPS server is the web host's (<vtr/web_host/https.hpp>; decision 0103).
  target_include_directories(m1_sim_https PRIVATE ${VTR_ROOT}/hal/virtio/tests
    ${VTR_ROOT}/platforms/web-host/common/include)
  m1_sim_fault_rows(m1_sim_https "m1-sim https" 120 loss duplication corruption jitter
    "every fault")
  # A test build: the test credentials are allowed (credentials_check.hpp).
  target_compile_definitions(m1_sim_https PRIVATE VTR_WEB_APP_SIM_HTTPS VTR_WEB_APP_TLS
    VTR_WEB_APP_TLS_TEST)
  add_test(NAME m1_sim_https_budget COMMAND m1_sim_https "m1-sim https: a flood")
  m1_sim_props(m1_sim_https_budget "m1;sim" 120)
  # Peers that vanish after the handshake on one port, more than the TCP table holds,
  # while the other port is served (decision 0064).
  add_test(NAME m1_sim_https_vanishing COMMAND m1_sim_https "m1-sim https: peers that vanish")
  m1_sim_props(m1_sim_https_vanishing "m1;sim" 120)
  # 48 peers that read the server's flight slowly after it closes them (decision 0065's
  # drain limit).
  add_test(NAME m1_sim_https_slow_readers
           COMMAND m1_sim_https "m1-sim https: peers that read the server's flight slowly")
  m1_sim_props(m1_sim_https_slow_readers "m1;sim" 150)
  # A plain connection over the budget gets its 503, the handshake deadline, DNS-SD and
  # the key/leaf check, and KeyUpdate clients that never read giving their HTTPS slots
  # back.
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
  # The resource-exhaustion matrix on the TLS twin, with its HTTPS checks: the HTTPS
  # clients served again after each shortage, TLS slots and budget back to their quiet
  # values.
  m1_sim_shortages(m1_sim_https m1_sim_https 120 ${m1_shortages})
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
  set(shortages "transmit buffer" "receive swap" "device transmit ring" "USB request pool"
    "application pages" "request arena")
  if(board STREQUAL "3b_lan")
    list(APPEND defs VTR_WEB_APP_BOARD_RPI_3B VTR_WEB_APP_NIC_LAN95XX)
    list(REMOVE_ITEM shortages "device transmit ring")
  else()
    string(TOUPPER ${board} board_upper)
    list(APPEND defs VTR_WEB_APP_BOARD_RPI_${board_upper})
  endif()
  vtr_test(NAME ${t} SOURCES ${m1_sim_common} sim/board_rpi.cpp sim/rpi.cpp
    ARGS "m1-sim fault matrix: clean link" LABELS "m1;sim" TIMEOUT 120
    DEPS ${web_app_deps} dhcp netstack dwc2 usb lan95xx sdhci sd simulation random)
  if(TARGET ${t})
    target_include_directories(${t} PRIVATE ${VTR_ROOT}/hal/dwc2/tests ${VTR_ROOT}/hal/lan95xx/tests ${VTR_ROOT}/hal/sdhci/tests)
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
