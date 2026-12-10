# A reverse proxy forwarding bodies without an intermediate copy (phase 7). The run test is
# hermetic: --self-test runs an origin, the proxy and a client in one process on loopback.
vtr_example(NAME reverse_proxy SOURCES proxy.cpp DEPS http uring executor RUN ARGS --self-test)
# The simulated twin (C-I1, C-I2): the same handler, origin and self test (proxy_app.hpp)
# on three native-stack hosts, fixed seeds, link faults, smuggling and splitting end to end.
vtr_test(NAME reverse_proxy_sim SOURCES sim.cpp LABELS "sim" TIMEOUT 300
  DEPS http netstack simulation executor pools random)
if(TARGET reverse_proxy_sim)
  target_include_directories(reverse_proxy_sim PRIVATE ${VTR_ROOT}/libraries/net/netstack/tests)
endif()
