// The async-io contract suites over Registered I/O on loopback, each case over IPv4 and over
// IPv6. The listener and both ends of a connection are registered sockets.
#include "fixtures.hpp"

#include <string_view>
#include <vtr/io/testing/datagram_contract.hpp>
#include <vtr/io/testing/stream_exchange_contract.hpp>

using namespace vtr;
using namespace vtr::rio::testing;
using io::ipv4_endpoint;
using io::ipv6_endpoint;

namespace {
template <class E>
bool stream_over(std::string_view name) {
  stream_fixture<E> fixture;
  const io::testing::report r = io::testing::run_stream_exchange_case(fixture, name);
  print(r);
  return r.ok();
}
bool stream_case(std::string_view name) {
  return stream_over<ipv4_endpoint>(name) && stream_over<ipv6_endpoint>(name);
}
template <class E>
bool datagram_over(std::string_view name) {
  datagram_fixture<E> fixture;
  const io::testing::report r = io::testing::run_datagram_case(fixture, name);
  print(r);
  return r.ok();
}
bool datagram_case(std::string_view name) {
  return datagram_over<ipv4_endpoint>(name) && datagram_over<ipv6_endpoint>(name);
}
} // namespace

TEST_CASE("rio: stream contract: written bytes arrive intact, both ways") {
  CHECK(stream_case("transfer"));
}
TEST_CASE("rio: stream contract: a bulk transfer arrives complete and in order") {
  CHECK(stream_case("bulk"));
}
TEST_CASE("rio: stream contract: writes are sent, and complete, in the order issued") {
  CHECK(stream_case("issue_order"));
}
TEST_CASE("rio: stream contract: writes of several coroutines arrive in order") {
  CHECK(stream_case("several_writers"));
}
TEST_CASE("rio: stream contract: a completed write's bytes are not touched again") {
  CHECK(stream_case("untouched_after_completion"));
}
TEST_CASE("rio: stream contract: a half close gives the end; the other direction goes on") {
  CHECK(stream_case("half_close"));
}
TEST_CASE("rio: stream contract: an empty shutdown write gives the end") {
  CHECK(stream_case("shutdown_alone"));
}
TEST_CASE("rio: stream contract: a canceled read loses no bytes") {
  CHECK(stream_case("cancel_read_local"));
}
TEST_CASE("rio: stream contract: a read waits through many writes of its own end") {
  CHECK(stream_case("read_through_writes"));
}
TEST_CASE("rio: stream contract: operations with a canceled token end canceled") {
  CHECK(stream_case("precanceled"));
}
TEST_CASE("rio: stream contract: a canceled queued write sends nothing") {
  CHECK(stream_case("cancel_queued_write"));
}
TEST_CASE("rio: stream contract: close ends the outstanding operations with closed") {
  CHECK(stream_case("close_ends_outstanding"));
}
TEST_CASE("rio: stream contract: after the peer's close, reads end and writes fail") {
  CHECK(stream_case("peer_close"));
}
TEST_CASE("rio: stream contract: an abort gives the peer a reset") {
  CHECK(stream_case("abort_resets_peer"));
}

TEST_CASE("rio: datagram contract: a datagram and its reply to the reported source") {
  CHECK(datagram_case("roundtrip"));
}
TEST_CASE("rio: datagram contract: message boundaries are kept") {
  CHECK(datagram_case("boundaries"));
}
TEST_CASE("rio: datagram contract: a datagram larger than the buffer is truncated") {
  CHECK(datagram_case("truncation"));
}
TEST_CASE("rio: datagram contract: a canceled receive returns its buffer") {
  CHECK(datagram_case("cancel_receive"));
}
TEST_CASE("rio: datagram contract: binding a bound endpoint throws state_conflict") {
  CHECK(datagram_case("bind_in_use"));
}
TEST_CASE("rio: datagram contract: a closed socket's receives and sends throw state_conflict") {
  CHECK(datagram_case("closed_socket_throws"));
}
TEST_CASE("rio: datagram contract: a port unreachable is a value on the next receive, once") {
  CHECK(datagram_case("icmp_error_is_value"));
}
