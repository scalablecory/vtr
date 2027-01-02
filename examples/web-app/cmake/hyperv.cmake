# The Hyper-V image's twin (platforms/hyperv-x86_64 defines the image): its composition
# (hyperv_app.hpp) over the bus, NetVSC and StorVSC on the simulated VMBus host. Built as the
# test image is (the test services). x86-64 hosts only, as hal/hyperv is. No vouched row: the
# driver vouches for no checksum.
if(VTR_FREESTANDING OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
  return()
endif()
vtr_test(NAME m1_sim_hyperv SOURCES ${m1_sim_common} sim/board_hyperv.cpp sim/hyperv.cpp
  ARGS "m1-sim fault matrix: clean link" LABELS "m1;sim"
  DEPS ${web_app_deps} dhcp netstack hyperv sync simulation random TIMEOUT 120)
if(TARGET m1_sim_hyperv)
  target_include_directories(m1_sim_hyperv PRIVATE
    ${VTR_ROOT}/platforms/web-host/hyperv/include)
  target_compile_definitions(m1_sim_hyperv PRIVATE VTR_WEB_APP_SIM_HYPERV
    VTR_WEB_APP_TEST_SERVICES)
  m1_sim_fault_rows(m1_sim_hyperv m1-sim 120 loss duplication corruption jitter "every fault")
  m1_sim_board(m1_sim_hyperv)
  m1_sim_full_ring(m1_sim_hyperv 60)
  # The bring-up, the adapter's losses and the disk's (sim/hyperv.cpp), all of them.
  add_test(NAME m1_sim_hyperv_host COMMAND m1_sim_hyperv "m1-sim hyperv:")
  m1_sim_props(m1_sim_hyperv_host "m1;sim" 120)
endif()
