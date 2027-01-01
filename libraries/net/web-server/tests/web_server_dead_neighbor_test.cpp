// A download over HTTP/3 from a machine without an operating system, beside connections to
// addresses at which nobody is: what the server sends them waits for a hardware address that never
// comes, and must not hold up who can be reached.
#include "quic_crowd.hpp"
#include "two_machines.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <vtr/core/endian.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h3.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/routes.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::addr;

namespace {

constexpr std::size_t large_size = 200 * 1024;

struct shop {
  exec::executor* loop = nullptr;
  time::instant opens{}; // when the large page is there
  std::string large = std::string(large_size, 'l');
};
std::string_view porch(const shop&) { return "come in"; }
web::handler_task<std::string_view> large_page(web::arena&, shop& at) {
  (void)co_await at.loop->sleep_until(at.opens);
  co_return at.large;
}
struct pages : web::routes<web::get<"/large", large_page>, web::get<"/porch", porch>> {};

struct world : two_machines::pair {
  shop at{.loop = &server.loop()};
  paged_buffer_pool<> frames{2048};
  lamp_house::quic_crowd in{{}};
  bool guest_left = false;
};
using guest_type = lamp_house::quic_guest_over<net::udp6_socket>;

task<void> serves(world& on) {
  co_await web::serve<pages>(on.server, on.at, web::port{443}, web::https{}, web::h3{},
                             on.stop.token());
}
task<void> stays(world& on, guest_type& guest, net::udp6_socket& socket, io::cancel_token stop) {
  co_await guest.run_at(socket, on.client.loop(), {on.server_address(), 443}, stop);
  on.guest_left = true;
}

// The first datagram of a client at `from`, as it comes from the server's card: nobody is there.
void knocks(world& on, io::ipv4_address from, std::uint16_t port) {
  constexpr std::size_t udp = 8;
  net::stack& server = on.server.tcp_ip();
  const io::ipv4_address own = on.server_address().v4();
  lease frame = on.frames.try_acquire();
  REQUIRE(!frame.empty());
  const auto room = frame.spare();
  const auto packet = room.subspan(ethernet::header_size);
  const auto datagram = packet.subspan(ip::header_size);
  guest_type stranger(on.in);
  const std::size_t size =
      stranger.begin(datagram.subspan(udp), on.client.loop().now(), {on.server_address(), 443});
  store_be16(datagram.data(), port);
  store_be16(datagram.data() + 2, 443);
  store_be16(datagram.data() + 4, static_cast<std::uint16_t>(udp + size));
  store_be16(datagram.data() + 6, 0); // no checksum (RFC 768)
  ip::header head;
  head.total_length = static_cast<std::uint16_t>(ip::header_size + udp + size);
  head.ttl = 64;
  head.protocol = ip::proto::udp;
  head.source = from;
  head.destination = own;
  ip::write(packet, head);
  ethernet::write(room, {server.mac(), {}, ethernet::type_ipv4});
  frame.commit(static_cast<std::uint32_t>(ethernet::header_size + head.total_length));
  server.input(std::move(frame));
}

// How long the large page takes from the moment in which it is there. So many strangers come in the
// same moment: whatever comes later, a datagram or a wake, would end a pause of the server's.
task<void> downloads(world& on, std::size_t strangers, time::duration& took) {
  exec::executor& loop = on.client.loop();
  guest_type guest(on.in);
  auto socket = on.client.tcp_ip().udp6_bind(0);
  io::cancel_source enough;
  guest.ask();
  loop.spawn(stays(on, guest, socket, enough.token()));
  co_await on.settle();
  CHECK_EQ(guest.answered(), 1u);
  // So many neighbors are being asked for that the stack refuses another.
  auto other = on.server.tcp_ip().udp_bind(5001);
  for (std::uint8_t i = 0; i < 16; ++i) {
    lease some = on.frames.try_acquire();
    some.commit(100);
    (void)co_await other.send_to(std::move(some), {addr(static_cast<std::uint8_t>(220 + i)), 9});
  }
  const net::stack_stats& seen = on.server.tcp_ip().stats();
  const std::uint64_t refused = seen.arp_pending_dropped;
  CHECK(refused > 0u);
  on.at.opens = loop.now() + 500_ms; // the neighbors are asked for for some seconds
  guest.ask("/large");
  (void)co_await loop.sleep_until(on.at.opens);
  for (std::size_t i = 0; i < strangers; ++i)
    knocks(on, addr(100), static_cast<std::uint16_t>(6000 + i));
  while (guest.answered() < 2 && loop.now() < on.at.opens + 2_s)
    (void)co_await loop.sleep_for(time::microseconds(100));
  took = loop.now() - on.at.opens;
  CHECK_EQ(guest.answered(), 2u);
  CHECK(seen.arp_pending_dropped >= refused + strangers); // what the server told them
  enough.request_cancel();
  while (!on.guest_left)
    (void)co_await loop.sleep_for(1_ms);
}

time::duration with(std::size_t strangers) {
  world here;
  time::duration took{};
  here.run(serves(here), downloads(here, strangers, took));
  std::printf("  %zu strangers: %lld us\n", strangers, static_cast<long long>(took.ns / 1000));
  return took;
}

} // namespace

TEST_CASE("web server: connections to addresses where nobody is hold up no download over HTTP/3") {
  const time::duration alone = with(0);
  CHECK_EQ(with(1).ns, alone.ns);
  CHECK_EQ(with(30).ns, alone.ns);
}
