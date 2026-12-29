// What the machine refuses and what one call to Windows does not carry: no socket to be had,
// an address that is not ours, multicast on the loopback interface, and a gather write
// larger than 1 GiB.
#include "fixtures.hpp"

#include <optional>
#include <span>
#include <vector>
#include <vtr/io/gather.hpp>
#include <vtr/io/testing/thrown.hpp>

#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>

using namespace vtr;
using namespace vtr::iocp::testing;
using io::ipv4_address;
using io::ipv4_endpoint;
using io::testing::caught;
using io::testing::caught_from;
using io::testing::thrown;
using iocp::port;
using iocp::tcp_stream;
using iocp::udp_socket;

namespace {
constexpr auto group = ipv4_address::from_octets(239, 255, 77, 7);
constexpr auto loopback_interface = ipv4_address::from_octets(127, 0, 0, 1);

struct accepted {
  bool done = false;
  std::optional<tcp_stream> stream;
  io::error code{};
};
task<void> accept(iocp::tcp_listener& listener, accepted* out) {
  auto s = co_await listener.accept();
  if (s)
    out->stream = std::move(*s);
  else
    out->code = s.error();
  out->done = true;
}

// A socket in the group on the loopback interface.
udp_socket member(port& p, bool loop, std::uint8_t ttl = 1) {
  return udp_socket::bind(p, loopback<ipv4_endpoint>(),
                          {.multicast_group = group,
                           .multicast_interface = loopback_interface,
                           .multicast_ttl = ttl,
                           .multicast_loop = loop});
}
struct arrival {
  bool done = false;
  std::optional<io::datagram_info<ipv4_endpoint>> info;
};
task<void> receive(udp_socket& s, lease buffer, arrival* out, io::cancel_token stop) {
  auto c = co_await s.receive_from(std::move(buffer), stop);
  if (c.status)
    out->info = *c.status;
  out->done = true;
}
task<void> send(udp_socket& s, lease buffer, ipv4_endpoint to) {
  buffer.append(3);
  auto c = co_await s.send_to(std::move(buffer), to);
  CHECK(c.status && *c.status == 3u);
}
// What `to` receives of a datagram that `from` sends to the group, if anything in a second.
arrival exchanged(port& p, buffer_pool& pool, udp_socket& from, udp_socket& to) {
  arrival got;
  io::cancel_source stop;
  start_detached(receive(to, pool.try_acquire(), &got, stop.token()));
  CHECK(drive(p, send(from, pool.try_acquire(), {group, to.local_endpoint().port()})));
  if (!turn_until(p, [&] { return got.done; })) {
    stop.request_cancel();
    REQUIRE(turn_until(p, [&] { return got.done; }));
  }
  return got;
}

// Clients that are connected, or not, to a listener that nobody accepts at.
struct crowd {
  int connected = 0;
  int ended = 0;
};
task<void> knock(port& p, ipv4_endpoint to, io::cancel_token stop, tcp_stream* out, crowd* all) {
  try {
    auto s = co_await iocp::connect(p, to, stop);
    if (s) {
      *out = std::move(*s);
      ++all->connected;
    }
  } catch (const vtr::failure&) { // refused, for the queue is full
  }
  ++all->ended;
}
// How many of so many are connected a second after they came all at once.
int connected_of(int clients, int backlog) {
  port p;
  auto listener = iocp::tcp_listener::listen(p, loopback<ipv4_endpoint>(), backlog);
  std::vector<tcp_stream> streams(static_cast<std::size_t>(clients));
  crowd all;
  io::cancel_source stop;
  for (tcp_stream& one : streams)
    start_detached(knock(p, listener.local_endpoint(), stop.token(), &one, &all));
  const auto end = iocp::monotonic_clock{}.now() + time::seconds(1);
  while (all.ended != clients && iocp::monotonic_clock{}.now() < end)
    p.wait(end);
  const int connected = all.connected;
  stop.request_cancel();
  CHECK(turn_until(p, [&] { return all.ended == clients; }));
  return connected;
}
} // namespace

TEST_CASE("iocp: a listener's queue holds as many as it was asked for, and not 200") {
  CHECK_EQ(connected_of(1000, 4096), 1000);
  CHECK_EQ(connected_of(1000, 0x7fffffff), 1000); // SOMAXCONN
  CHECK_EQ(connected_of(250, 250), 250);
  // Fewer when fewer are asked for: this counts what Windows' queue holds, and nothing else.
  CHECK(connected_of(300, 16) < 250);
}

TEST_CASE("iocp: an accept without a free descriptor ends with no_descriptors, and the listener "
          "goes on") {
  port p;
  auto listener = iocp::tcp_listener::listen(p, loopback<ipv4_endpoint>());
  accepted got;
  refuse_sockets(1, WSAEMFILE);
  start_detached(accept(listener, &got));
  CHECK(got.done);
  CHECK(!got.stream);
  CHECK(got.code == io::error::no_descriptors);
  CHECK_EQ(p.in_flight(), 0u);
  got = {};
  start_detached(accept(listener, &got));
  tcp_stream client;
  REQUIRE(drive(p, connect_into(p, listener.local_endpoint(), &client)));
  REQUIRE(turn_until(p, [&] { return got.done; }));
  REQUIRE(got.stream.has_value());
  CHECK(got.stream->peer_endpoint() == client.local_endpoint());
}

TEST_CASE("iocp: listening on and binding to an address not ours throws address_unavailable") {
  port p;
  constexpr caught not_ours{thrown::invalid_argument, vtr::errc::address_unavailable};
  // An address set aside for documentation (RFC 5737): no machine has it.
  constexpr ipv4_endpoint at{ipv4_address::from_octets(192, 0, 2, 1), 0};
  const unsigned before = open_handles();
  for (int i = 0; i < 50; ++i) {
    CHECK(caught_from([&] { (void)iocp::tcp_listener::listen(p, at); }) == not_ours);
    CHECK(caught_from([&] { (void)udp_socket::bind(p, at); }) == not_ours);
  }
  CHECK(open_handles() < before + 25);
}

TEST_CASE("iocp: a multicast datagram arrives with the group as its destination") {
  port p;
  fixed_buffer_pool<256, 2> pool;
  auto to = member(p, true);
  auto from = member(p, true);
  const arrival got = exchanged(p, pool, from, to);
  REQUIRE(got.info.has_value());
  CHECK(got.info->destination == group);
  CHECK(got.info->source == from.local_endpoint());
  CHECK_EQ(got.info->size, 3u);
}

TEST_CASE("iocp: the multicast options reach the socket, and only the receiver's loop counts") {
  port p;
  fixed_buffer_pool<256, 2> pool;
  auto deaf = member(p, false, 3);
  CHECK_EQ(option_of(deaf.socket(), IPPROTO_IP, IP_MULTICAST_TTL), 3);
  CHECK_EQ(option_of(deaf.socket(), IPPROTO_IP, IP_MULTICAST_LOOP), 0);
  CHECK_EQ(static_cast<std::uint32_t>(option_of(deaf.socket(), IPPROTO_IP, IP_MULTICAST_IF)),
           ::htonl(loopback_interface.value));
  auto open = member(p, true);
  CHECK_EQ(option_of(open.socket(), IPPROTO_IP, IP_MULTICAST_LOOP), 1);
  CHECK(exchanged(p, pool, deaf, open).info.has_value());
  CHECK(!exchanged(p, pool, open, deaf).info.has_value());
}

namespace {
constexpr std::size_t most = std::size_t{1} << 30; // what one gather write takes
constexpr std::size_t part = most / 8 + 4096;      // of max_ranges parts, so a little more

struct written {
  std::vector<std::size_t> sizes; // of each write that it took
  bool done = false;
};
task<void> write_all(tcp_stream& s, lease table, written* out) {
  while (io::gather::remaining(table) != 0) {
    auto c =
        co_await s.write_gather(std::move(table), {}, io::write_option::flush_and_shutdown_write);
    if (!c.status)
      break;
    out->sizes.push_back(*c.status);
    table = std::move(c.buffer);
    io::gather::advance(table, *c.status);
  }
  out->done = true;
}
struct counted {
  std::size_t bytes = 0;
  bool ended = false; // the peer's end of stream was read
};
task<void> read_all(tcp_stream& s, buffer_pool& pool, counted* out) {
  for (;;) {
    auto c = co_await s.read(pool.try_acquire());
    if (!c.status)
      co_return;
    if (*c.status == 0)
      break;
    out->bytes += *c.status;
  }
  out->ended = true;
}
} // namespace

TEST_CASE("iocp: a gather over 1 GiB goes in parts, and the stream's end follows the last") {
  port p;
  static fixed_buffer_pool<1 << 20, 2> pool; // too large for the stack
  const std::vector<std::byte> bytes(part);
  lease table = pool.try_acquire();
  REQUIRE(io::gather::begin(table));
  // Every range is the same memory: only their sizes matter here.
  for (std::size_t i = 0; i < io::gather::max_ranges; ++i)
    REQUIRE(io::gather::add_borrowed(table, bytes));
  auto listener = iocp::tcp_listener::listen(p, loopback<ipv4_endpoint>());
  tcp_stream client, server;
  start_detached(accept_into(listener, &server));
  REQUIRE(drive(p, connect_into(p, listener.local_endpoint(), &client)));
  REQUIRE(turn_until(p, [&] { return server.socket() != iocp::no_socket; }));
  written out;
  counted in;
  start_detached(write_all(client, std::move(table), &out));
  REQUIRE(drive(p, read_all(server, pool, &in)));
  CHECK(out.done);
  REQUIRE(out.sizes.size() == 2);
  CHECK_EQ(out.sizes[0], most);
  CHECK_EQ(out.sizes[1], part * io::gather::max_ranges - most);
  CHECK_EQ(in.bytes, part * io::gather::max_ranges);
  CHECK(in.ended);
}
