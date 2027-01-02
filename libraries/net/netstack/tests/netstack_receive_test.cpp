// tcp_stream under the receive contract (io::receive_stream), and the stream contract over it
// through io::read_by_lease.
#include "netstack_test.hpp"
#include "receive_fixture.hpp"

#include <memory>

namespace {

using looking = receive_fixture<stream_fixture>;
using by_lease = receive_fixture<stream_fixture, io::read_by_lease<net::tcp_stream>>;

sim::link_config lossy() {
  sim::link_config link;
  link.loss = 0.03;
  link.duplicate = 0.02;
  link.jitter = microseconds(300);
  return link;
}

} // namespace

TEST_CASE("netstack: a TCP stream keeps every rule of the receive contract") {
  for (const std::uint32_t window : {8192u, 65536u, 1u << 20})
    CHECK(passes_receive_contract(
        [&] { return std::make_unique<looking>(1, sim::link_config{}, window); }));
}

TEST_CASE("netstack: a TCP stream keeps the receive contract over a link that loses segments") {
  for (const std::uint64_t seed : {1u, 2u, 3u, 4u})
    CHECK(passes_receive_contract([&] { return std::make_unique<looking>(seed, lossy()); }, false));
}

TEST_CASE("netstack: the stream suite passes with read() made of wait, data and consume") {
  for (const char* const name : io::testing::stream_case_names) {
    by_lease fixture;
    const auto said = io::testing::run_stream_case(fixture, name);
    print(said);
    CHECK(said.ok());
  }
}

TEST_CASE("netstack: consuming more than there is stops the program") {
  CHECK(testing::panics_saying("bytes <= data().size()", [] {
    looking fixture;
    fixture.run(io::testing::receive_cases::consumes_too_much(fixture));
  }));
}
