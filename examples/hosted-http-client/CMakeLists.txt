# An HTTP client on io_uring (phase 7). The run test is hermetic: --self-test serves on
# loopback in the same process and fetches from it.
vtr_example(NAME hosted_http_client SOURCES client.cpp DEPS http uring executor RUN
  ARGS --self-test)
