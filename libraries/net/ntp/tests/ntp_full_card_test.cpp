// The two clients and the server over the native stack with a network card that has no place for
// what they send: each hears it, counts it, waits as it does for any failure, and works once the
// card takes frames again.
#include <vtr/net/testing/full_card.hpp>
#include <vtr/net/testing/sim_network.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vtr/core/endian.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/ntp/full_client.hpp>
#include <vtr/ntp/ntp.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::testing::addr;
using net::testing::full_card;

namespace {
const ntp::leap_table leaps = ntp::leap_table::builtin();

struct sim_clock {
  const exec::executor* loop;
  ntp::duration ahead{};
  ntp::instant base = *leaps.to_tai({timebase::days_from_civil(2026, 12, 11) * 86400, 0, false});
  [[nodiscard]] ntp::instant tai_now() const {
    return base + ahead + ntp::duration::nanoseconds(loop->now().ns);
  }
  [[nodiscard]] static ntp::server_status status() {
    return {.synchronized = true, .stratum = 1, .reference_id = ntp::code("GPS\0")};
  }
};

using answer = std::expected<ntp::sample, ntp::query_error>;

// A client's machine and a server's, 1 s ahead, which know each other.
struct two_machines {
  net::testing::sim_network sim{3};
  net::testing::sim_host& server = sim.add_host(1);
  net::testing::sim_host& client = sim.add_host(2);
  sim_clock ours{&sim.ex}, theirs{&sim.ex, ntp::duration::seconds(1)};
  fixed_buffer_pool<128, 16> pool;
  ntp::server_config server_config{.seed = random::key{1, 2}};
  ntp::server_stats server_stats;
  ntp::client_config client_config{.seed = random::key{3, 4}};
  ntp::client_stats client_stats;
  ntp::full_client_stats full_stats{};
  io::cancel_source stop;
  const io::ipv4_endpoint at{addr(1), ntp::port};

  two_machines() {
    sim.ex.spawn(serve());
    std::optional<answer> first;
    sim.ex.spawn(ask(first));
    sim.run_until([&] { return first.has_value(); }, time::seconds(20));
    VTR_ASSERT(first && *first);
    client_stats = {};
  }
  ~two_machines() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, time::seconds(60));
  }
  task<void> serve() {
    auto socket = server.net.udp_bind(ntp::port);
    ntp::server<net::udp_socket, exec::executor, sim_clock> it(socket, sim.ex, theirs, leaps, pool,
                                                               server_config, server_stats);
    co_await it.run(stop.token());
  }
  task<void> ask(std::optional<answer>& out) {
    auto socket = client.net.udp_bind(0);
    ntp::client<net::udp_socket, exec::executor, sim_clock> it(socket, sim.ex, ours, leaps, pool,
                                                               client_config, client_stats);
    answer got = co_await it.query(at);
    out = std::move(got);
  }
  task<void> poll() {
    auto socket = client.net.udp_bind(0);
    ntp::full_client<net::udp_socket, exec::executor, sim_clock, 4> it(
        socket, sim.ex, ours, leaps, pool, {.seed = random::key{5, 6}}, full_stats);
    VTR_ASSERT(it.add_server(at).has_value());
    (void)co_await it.run([](void*, const ntp::adjustment&) noexcept {}, this, stop.token());
  }
  void pass(time::duration how_long) {
    const time::instant until = sim.w.now() + how_long;
    sim.w.at(until, [] {});
    sim.run_until([&] { return sim.w.now() >= until; }, how_long + time::seconds(1));
  }
};
} // namespace

TEST_CASE("ntp full card: a query waits out each attempt whose request the card refused") {
  two_machines on;
  const time::instant from = on.sim.w.now();
  std::optional<answer> got;
  {
    full_card card(on.client.net);
    on.sim.ex.spawn(on.ask(got));
    REQUIRE(on.sim.run_until([&] { return got.has_value(); }, time::seconds(30)));
    CHECK(!*got && got->error() == ntp::query_error::io);
    CHECK_EQ(card.refused, 3u);
  }
  CHECK_EQ(on.client_stats.socket_errors, 3u);
  CHECK_EQ(on.client_stats.sent, 0u);
  CHECK(on.sim.w.now() - from == time::seconds(15)); // three attempts of 5 s
  got.reset();
  std::optional<full_card> card(std::in_place, on.client.net);
  on.sim.ex.spawn(on.ask(got));
  on.pass(time::seconds(7)); // the second attempt's request is refused, too
  card.reset();
  REQUIRE(on.sim.run_until([&] { return got.has_value(); }, time::seconds(30)));
  CHECK(got->has_value());
  CHECK_EQ(on.client_stats.sent, 1u);
}

TEST_CASE("ntp full card: the full client counts no request that the card refused, and goes on") {
  two_machines on;
  std::optional<full_card> card(std::in_place, on.client.net);
  on.sim.ex.spawn(on.poll());
  on.pass(time::seconds(3));
  const auto refused = card->refused;
  CHECK(refused >= 1 && refused <= 4); // a burst asks every 2 s: no loop
  CHECK_EQ(on.full_stats.socket_errors, refused);
  CHECK_EQ(on.full_stats.sent, 0u);
  card.reset();
  on.pass(time::seconds(100));
  CHECK(on.full_stats.sent > 0);
  CHECK_EQ(on.full_stats.socket_errors, refused);
}

TEST_CASE("ntp full card: a server whose answers the card refused tells the next one the time at "
          "which its request came") {
  two_machines on;
  on.pass(time::seconds(60)); // its limit on one address is far away
  const auto errors = on.server_stats.socket_errors;
  {
    full_card card(on.server.net);
    auto raw = on.client.net.udp_bind(0);
    for (unsigned i = 1; i <= 5; ++i) {
      lease request = on.pool.try_acquire();
      const auto bytes = request.append(ntp::packet_size);
      std::memset(bytes.data(), 0, bytes.size());
      bytes[0] = std::byte{0x23}; // version 4, from a client
      bytes[40] = static_cast<std::byte>(i);
      REQUIRE(raw.send_to(std::move(request), on.at).await_resume().status.has_value());
    }
    on.pass(time::microseconds(500));
    CHECK(card.refused >= 5u);
    CHECK_EQ(on.server_stats.socket_errors, errors + 5); // at once: no pause after the first
  }
  std::optional<answer> got;
  on.sim.ex.spawn(on.ask(got));
  REQUIRE(on.sim.run_until([&] { return got.has_value(); }, time::seconds(30)));
  REQUIRE(got->has_value());
  const auto wrong = (*got)->offset - ntp::duration::seconds(1);
  CHECK(wrong < ntp::duration::nanoseconds(100'000));
  CHECK(ntp::duration::nanoseconds(-100'000) < wrong);
}

TEST_CASE("ntp full card: requests from addresses where nobody is cost a server no time") {
  two_machines on;
  on.pass(time::seconds(60));
  // So many addresses are being asked for that the stack refuses another.
  auto other = on.server.net.udp_bind(5001);
  for (std::uint8_t i = 0; i < 16; ++i) {
    lease some = on.pool.try_acquire();
    some.commit(50);
    (void)other.send_to(std::move(some), {addr(static_cast<std::uint8_t>(100 + i)), 9})
        .await_resume();
  }
  const auto errors = on.server_stats.socket_errors;
  for (std::uint8_t i = 1; i <= 5; ++i) {
    constexpr std::uint16_t udp = 8, datagram = udp + ntp::packet_size;
    std::array<std::byte, ethernet::header_size + ip::header_size + datagram> frame{};
    const auto packet = std::span(frame).subspan(ethernet::header_size);
    ethernet::write(frame, {on.server.net.mac(), {}, ethernet::type_ipv4});
    ip::header head;
    head.total_length = ip::header_size + datagram;
    head.ttl = 64;
    head.protocol = ip::proto::udp;
    head.source = addr(static_cast<std::uint8_t>(200 + i));
    head.destination = addr(1);
    ip::write(packet, head);
    const auto inside = packet.subspan(ip::header_size);
    store_be16(inside.data(), 6000);
    store_be16(inside.data() + 2, ntp::port);
    store_be16(inside.data() + 4, datagram); // and no checksum (RFC 768)
    inside[udp] = std::byte{0x23};
    inside[udp + 40] = static_cast<std::byte>(i);
    lease given = on.pool.try_acquire();
    REQUIRE(given.capacity() >= frame.size());
    std::memcpy(given.append(frame.size()).data(), frame.data(), frame.size());
    on.server.net.input(std::move(given));
  }
  on.pass(time::microseconds(500));
  CHECK_EQ(on.server_stats.socket_errors, errors + 5); // at once: no pause after the first
}

TEST_CASE("ntp full card: a server whose answer the card refused answers the next request") {
  two_machines on;
  const auto before = on.server_stats.socket_errors;
  std::optional<answer> got;
  std::optional<full_card> card(std::in_place, on.server.net);
  on.sim.ex.spawn(on.ask(got));
  on.pass(time::seconds(1));
  CHECK_EQ(card->refused, 1u);
  CHECK_EQ(on.server_stats.socket_errors, before + 1);
  card.reset();
  REQUIRE(on.sim.run_until([&] { return got.has_value(); }, time::seconds(30)));
  CHECK(got->has_value()); // by its second request
  CHECK_EQ(on.client_stats.sent, 2u);
}
