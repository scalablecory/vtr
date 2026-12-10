# An HTTP client on io_uring (phase 7). The run test is hermetic: --self-test serves on
# loopback in the same process and fetches from it.
vtr_example(NAME hosted_http_client SOURCES client.cpp DEPS http uring executor RUN
  ARGS --self-test)
# The simulated twin (C-I1, C-I2): the same exchange (client_app.hpp) over the native stack
# on two simulated hosts, fixed seeds, loss, duplication and reordering.
vtr_test(NAME hosted_http_client_sim SOURCES sim.cpp LABELS "sim"
  DEPS http netstack simulation executor pools random)
if(TARGET hosted_http_client_sim)
  target_include_directories(hosted_http_client_sim PRIVATE
    ${VTR_ROOT}/libraries/net/netstack/tests)
endif()
