# A reverse proxy forwarding bodies without an intermediate copy (phase 7). The run test is
# hermetic: --self-test runs an origin, the proxy and a client in one process on loopback.
vtr_example(NAME reverse_proxy SOURCES proxy.cpp DEPS http uring executor RUN ARGS --self-test)
