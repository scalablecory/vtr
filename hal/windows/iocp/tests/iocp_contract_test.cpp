// The async-io contract suites over Windows' sockets on loopback, each case over IPv4 and
// over IPv6. Driven by a plain loop: the port needs no executor.
#include "fixtures.hpp"

#include <string_view>
#include <vtr/io/testing/clock_contract.hpp>
#include <vtr/io/testing/datagram_contract.hpp>
#include <vtr/io/testing/listener_contract.hpp>
#include <vtr/io/testing/socket_source_contract.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/io/testing/stream_source_contract.hpp>
#include <vtr/io/testing/write_level_contract.hpp>

#include <Windows.h>

using namespace vtr;
using namespace vtr::iocp::testing;
using io::ipv4_endpoint;
using io::ipv6_endpoint;

namespace {
// Runs case `name` with `run` on a fresh fixture; it must leave no operation in flight.
template <class Fixture, class Run>
bool passes(Fixture& fixture, Run run, std::string_view name) {
  const io::testing::report r = run(fixture, name);
  print(r);
  return r.ok() && fixture.events.table().in_use() == 0 && fixture.events.in_flight() == 0;
}
template <class E>
bool stream_over(std::string_view name, bool small_buffers) {
  stream_fixture<E> fixture;
  fixture.small_buffers = small_buffers;
  return passes(fixture, &io::testing::run_stream_case<stream_fixture<E>>, name);
}
bool stream_case(std::string_view name, bool small_buffers = false) {
  return stream_over<ipv4_endpoint>(name, small_buffers) &&
         stream_over<ipv6_endpoint>(name, small_buffers);
}
template <class E>
bool datagram_over(std::string_view name) {
  datagram_fixture<E> fixture;
  return passes(fixture, &io::testing::run_datagram_case<datagram_fixture<E>>, name);
}
bool datagram_case(std::string_view name) {
  return datagram_over<ipv4_endpoint>(name) && datagram_over<ipv6_endpoint>(name);
}
template <class E>
bool listener_over(std::string_view name) {
  listener_fixture<E> fixture;
  return passes(fixture, &io::testing::run_listener_case<listener_fixture<E>>, name);
}
template <class E>
bool stream_source_over(std::string_view name) {
  listener_fixture<E> fixture;
  return passes(fixture, &io::testing::run_stream_source_case<listener_fixture<E>>, name);
}
template <class E>
bool socket_source_over(std::string_view name) {
  socket_source_fixture<E> fixture;
  return passes(fixture, &io::testing::run_socket_source_case<socket_source_fixture<E>>, name);
}
} // namespace

TEST_CASE("iocp: stream contract: written bytes arrive intact") { CHECK(stream_case("transfer")); }
TEST_CASE("iocp: stream contract: a bulk transfer arrives complete and in order") {
  CHECK(stream_case("bulk"));
}
TEST_CASE("iocp: stream contract: both directions at once") { CHECK(stream_case("full_duplex")); }
TEST_CASE("iocp: stream contract: sends of owned buffers arrive in order") {
  CHECK(stream_case("owned_sends"));
}
TEST_CASE("iocp: stream contract: a half close gives EOF; the other direction goes on") {
  CHECK(stream_case("eof_and_half_close"));
}
TEST_CASE("iocp: stream contract: a canceled read returns its buffer; the stream goes on") {
  CHECK(stream_case("cancel_pending_read"));
}
TEST_CASE("iocp: stream contract: a read with a canceled token completes canceled") {
  CHECK(stream_case("precanceled"));
}
TEST_CASE("iocp: stream contract: the peer's close gives EOF or a reset") {
  CHECK(stream_case("peer_close_gives_eof"));
}
TEST_CASE("iocp: stream contract: flush, and a write that shuts down after its data") {
  CHECK(stream_case("write_modes"));
}
TEST_CASE("iocp: stream contract: a shutdown write with no data gives EOF") {
  CHECK(stream_case("shutdown_alone"));
}
TEST_CASE("iocp: stream contract: an owned write that shuts down gives up its lease") {
  CHECK(stream_case("owned_shutdown"));
}
TEST_CASE("iocp: stream contract: gather writes of copied and borrowed ranges arrive in order") {
  CHECK(stream_case("gather_sends"));
}
TEST_CASE("iocp: stream contract: gathers ending in a shutdown deliver every byte, then EOF") {
  CHECK(stream_case("gather_shutdown"));
}
TEST_CASE("iocp: stream contract: an empty gather with a shutdown still shuts down") {
  CHECK(stream_case("gather_shutdown_empty"));
}
TEST_CASE("iocp: stream contract: gathers through a stream without write_gather") {
  CHECK(stream_case("gather_sends_plain"));
  CHECK(stream_case("gather_shutdown_plain"));
}
TEST_CASE("iocp: stream contract: an abort gives the peer a reset, not EOF") {
  CHECK(stream_case("abort_resets_peer"));
  CHECK(stream_case("abort_before_read"));
}
TEST_CASE("iocp: stream contract: a closed end's operations throw closed, the leases back") {
  CHECK(stream_case("closed_end_throws"));
}
TEST_CASE("iocp: stream contract: a read into a full lease and a write after shutdown throw") {
  CHECK(stream_case("misuse_throws"));
}
TEST_CASE("iocp: stream contract: a write whose token was requested before it sends nothing") {
  CHECK(stream_case("precanceled_write"));
}
TEST_CASE("iocp: stream contract: a read waits through many writes of its own end") {
  CHECK(stream_case("read_through_writes"));
  CHECK(stream_case("read_through_writes", true)); // and the writes wait, each for room
}
TEST_CASE("iocp: with 4 KiB socket buffers, sends that shut down deliver every byte, then EOF") {
  for (const char* name : {"gather_shutdown", "write_modes", "owned_shutdown", "bulk"})
    CHECK(stream_case(name, true));
}

TEST_CASE("iocp: datagram contract: a datagram and its reply to the reported source") {
  CHECK(datagram_case("roundtrip"));
}
TEST_CASE("iocp: datagram contract: message boundaries are kept") {
  CHECK(datagram_case("boundaries"));
}
TEST_CASE("iocp: datagram contract: a datagram larger than the buffer is truncated") {
  CHECK(datagram_case("truncation"));
}
TEST_CASE("iocp: datagram contract: a canceled receive returns its buffer") {
  CHECK(datagram_case("cancel_receive"));
}
TEST_CASE("iocp: datagram contract: binding a bound endpoint throws state_conflict") {
  CHECK(datagram_case("bind_in_use"));
}
TEST_CASE("iocp: datagram contract: a closed socket's receives and sends throw state_conflict") {
  CHECK(datagram_case("closed_socket_throws"));
}
TEST_CASE("iocp: datagram contract: a port unreachable is a value on the next receive, once") {
  CHECK(datagram_case("icmp_error_is_value"));
}
TEST_CASE("iocp: datagram contract: a socket that never fragments still sends and receives") {
  CHECK(datagram_case("never_fragment"));
}

TEST_CASE("iocp: listener contract: connections wait for their accepts, in order") {
  CHECK(listener_over<ipv4_endpoint>("queued_in_order"));
  CHECK(listener_over<ipv6_endpoint>("queued_in_order"));
}
TEST_CASE("iocp: listener contract: a canceled accept loses no connection") {
  CHECK(listener_over<ipv4_endpoint>("cancels"));
  CHECK(listener_over<ipv6_endpoint>("cancels"));
}

TEST_CASE("iocp: socket source contract: two sockets at once, each on its own port") {
  CHECK(socket_source_over<ipv4_endpoint>("fresh"));
  CHECK(socket_source_over<ipv6_endpoint>("fresh"));
}
TEST_CASE("iocp: socket source contract: successive ports follow no stride") {
  CHECK(socket_source_over<ipv4_endpoint>("unpredictable"));
  CHECK(socket_source_over<ipv6_endpoint>("unpredictable"));
}
TEST_CASE("iocp: stream source contract: a connection carries bytes both ways") {
  CHECK(stream_source_over<ipv4_endpoint>("connects"));
  CHECK(stream_source_over<ipv6_endpoint>("connects"));
}
TEST_CASE("iocp: stream source contract: a port nobody listens on refuses") {
  CHECK(stream_source_over<ipv4_endpoint>("refused"));
  CHECK(stream_source_over<ipv6_endpoint>("refused"));
}
TEST_CASE("iocp: stream source contract: a canceled token gives no stream") {
  CHECK(stream_source_over<ipv4_endpoint>("cancels"));
  CHECK(stream_source_over<ipv6_endpoint>("cancels"));
}

namespace {
template <class E>
bool levels_over() {
  stream_fixture<E> fixture;
  const io::testing::report result = io::testing::run_write_level_contract(fixture);
  print(result);
  return result.ok() && fixture.events.table().in_use() == 0;
}
} // namespace

// Without `told`: what Windows was given isn't asked.
TEST_CASE("iocp: the write levels keep the order, end the output and complete alone") {
  CHECK(levels_over<ipv4_endpoint>());
  CHECK(levels_over<ipv6_endpoint>());
}

namespace {
task<void> flushes_nothing(stream_fixture<ipv4_endpoint>& on, int& out_ended) {
  auto [ours, peer] = co_await on.connect();
  const auto before = on.events.stats();
  for (const bool owned : {false, true}) {
    const auto done = owned ? co_await ours.write_owned({}, {}, io::flush)
                            : co_await ours.write({}, {}, io::flush);
    out_ended += done.status == 0u ? 1 : 0;
  }
  // Nothing was started, so neither ended in the call nor through the port.
  CHECK_EQ(on.events.stats().immediate, before.immediate);
  CHECK_EQ(on.events.stats().packets, before.packets);
}
} // namespace

TEST_CASE("iocp: a flush of no bytes ends in the call, without Windows") {
  stream_fixture<ipv4_endpoint> fixture;
  int ended = 0;
  CHECK(fixture.run(flushes_nothing(fixture, ended)));
  CHECK_EQ(ended, 2);
  CHECK_EQ(fixture.events.table().in_use(), 0u);
}

TEST_CASE("iocp: the monotonic clock passes the clock contract") {
  iocp::monotonic_clock clock;
  const char* wrong = io::testing::clock_contract(
      clock, [](time::duration d) { ::Sleep(static_cast<DWORD>(d.ns / 1'000'000 + 1)); });
  if (wrong != nullptr)
    std::fprintf(stderr, "  %s\n", wrong);
  CHECK(wrong == nullptr);
}
