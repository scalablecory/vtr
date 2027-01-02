// tcp_stream under the receive contract (io::receive_stream), and the stream contract over it
// through io::read_by_lease.
#include "netstack_test.hpp"
#include "receive_fixture.hpp"

#include <algorithm>
#include <memory>
#include <optional>
#include <random>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/testing/full_card.hpp>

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

TEST_CASE("netstack: what was received stays for its reader when the stack ends the connection") {
  const auto make = [] { return std::make_unique<looking>(); };
  CHECK(stack_end_loses_nothing(make, [](looking& on) { on.n.hosts[1]->net.end_connections(); }));
  // Somebody else has our address (RFC 5227 2.4): the second claim takes it.
  CHECK(stack_end_loses_nothing(make, [](looking& on) {
    const io::mac_address other{{0x02, 0, 0, 0, 0, 0x99}};
    sim::packet_port stranger(on.n.seg, other);
    for (int i = 0; i < 2; ++i) {
      lease claim = on.buffer();
      const auto frame = claim.append(60);
      std::ranges::fill(frame, std::byte{});
      ethernet::write(frame, {io::mac_address::broadcast(), other, ethernet::type_arp});
      ethernet::write_arp(frame.subspan(14),
                          {ethernet::arp_op::request, other, addr(2), {}, addr(2)});
      CHECK(stranger.try_transmit(std::move(claim)));
    }
  }));
}

namespace {
// Writes of any size, until the other end closes.
task<void> sends_always(looking& on, net::tcp_stream& to, std::uint64_t seed) {
  std::mt19937_64 dice(seed);
  try {
    for (;;) {
      lease some = on.buffer();
      (void)some.append(1 + static_cast<std::uint32_t>(dice() % (dice() % 2 == 0 ? 2048 : 600)));
      (void)co_await io::write_all(to, std::move(some), {}, io::flush);
      if (dice() % 50 == 0)
        co_await on.pause(milliseconds(static_cast<std::int64_t>(dice() % 2500)));
    }
  } catch (const vtr::failure&) { // closed
  }
  to.abort();
}
struct waited {
  std::uint64_t data = 0, full = 0;
  bool right = true;
};
// Waits for more than it has, often for nearly a window of it, and consumes some.
task<void> looks_always(looking& on, net::tcp_stream& from, std::uint64_t seed, waited& out) {
  std::mt19937_64 dice(seed + 1000);
  const auto upto = [&](std::size_t n) { return static_cast<std::size_t>(dice() % (n + 1)); };
  const std::size_t window = on.n.tcp_largest_window;
  std::size_t beyond = 0;
  for (int i = 0; i < 400; ++i) {
    const io::arrival said = co_await from.wait(beyond);
    out.data += said == io::arrival::data;
    out.full += said == io::arrival::full;
    if (said == io::arrival::data)
      out.right = out.right && from.data().size() > beyond;
    if (i / 100 % 2 == 0) { // keeps up: the window grows
      from.consume(from.data().size());
      beyond = 0;
      continue;
    }
    if (upto(20) == 0)
      co_await on.pause(milliseconds(static_cast<std::int64_t>(upto(3000))));
    const std::size_t there = from.data().size();
    from.consume(upto(2) == 0 ? there : upto(std::min<std::size_t>(there, 4000)));
    beyond = upto(1) == 0 ? from.data().size() : upto(window);
    if (upto(2) != 0)
      continue;
    // The most that is not too much: the first of these that waits at all.
    for (beyond = window; co_await from.wait(beyond) == io::arrival::full; ++out.full)
      beyond -= std::min(beyond, 1 + upto(1500));
  }
  from.close();
}
task<void> no_wait_stays(looking& on, std::uint64_t seed, waited& out) {
  auto [a, b] = co_await on.connect();
  co_await when_all(sends_always(on, a, seed), looks_always(on, b, seed, out));
}
} // namespace

TEST_CASE("netstack: no wait stays when the sender can't send and the reader doesn't consume") {
  waited all;
  for (std::uint64_t seed = 1; seed <= 60; ++seed) {
    sim::link_config link;
    link.latency = microseconds(static_cast<std::int64_t>(50 + seed * seed * 10));
    looking on(seed, link, 65536u << (seed % 4), 1u << 19);
    const bool ended = on.n.run(no_wait_stays(on, seed, all), seconds(4000));
    if (!ended)
      std::printf("seed %u: a wait stays\n", static_cast<unsigned>(seed));
    REQUIRE(ended);
  }
  CHECK(all.right);
  CHECK(all.data > 1000u);
  CHECK(all.full > 1000u);
}

namespace {
using a_full_card = std::optional<net::testing::full_card>;

task<void> sends_past_a_full_card(looking& on, net::tcp_stream& to, a_full_card& card) {
  try {
    for (int i = 0;; ++i) { // at last as much as the window lets through
      lease some = on.buffer();
      (void)some.append(2000);
      (void)co_await io::write_all(to, std::move(some), {}, io::flush);
      if (i == 1549) { // quiet, so that the next one starts a small window
        co_await on.pause(milliseconds(2500));
        CHECK(card.has_value());
      }
      if (i == 1550) {
        co_await on.pause(milliseconds(5));
        card.reset();
      }
    }
  } catch (const vtr::failure&) { // closed
  }
}
task<void> waits_while_the_card_is_full(looking& on, net::tcp_stream& from, net::tcp_stream& other,
                                        a_full_card& card, bool& waited) {
  // Nearly a window at a time and all of it at once: the window grows.
  std::size_t nearly = 60'000;
  for (std::size_t got = 0; got < 2'500'000;) {
    if (co_await from.wait(nearly) == io::arrival::full) {
      nearly -= nearly / 16;
      continue;
    }
    nearly += nearly / 4;
    got += from.data().size();
    from.consume(from.data().size());
  }
  co_await on.pause(milliseconds(200));
  card.emplace(on.n.hosts[1]->net);
  lease some = on.buffer();
  (void)some.append(2000);
  (void)co_await io::write_all(other, std::move(some), {}, io::flush);
  // What this opens is promised and not told: the card is asked for the other one's first.
  while (!from.data().empty())
    from.consume(from.data().size());
  const auto began = on.n.ex.now();
  for (std::size_t beyond = on.n.tcp_largest_window; on.n.ex.now() == began; beyond -= 500) {
    const io::arrival said = co_await from.wait(beyond);
    waited = said == io::arrival::full && on.n.ex.now() != began;
  }
  from.abort();
  other.abort();
}
task<void> past_a_full_card(looking& on, a_full_card& card, bool& waited) {
  auto [c, other] = co_await on.connect();
  auto [a, b] = co_await on.connect();
  co_await when_all(sends_past_a_full_card(on, a, card),
                    waits_while_the_card_is_full(on, b, other, card, waited));
}
} // namespace

TEST_CASE("netstack: a wait ends when the window shrinks before it was told of") {
  sim::link_config link;
  link.latency = milliseconds(2);
  looking on(1, link, 1u << 20, 1u << 19);
  a_full_card card;
  bool waited = false;
  CHECK(on.n.run(past_a_full_card(on, card, waited), seconds(60)));
  CHECK(waited);
}

namespace {
task<void> waits_past(net::tcp_stream& on, std::size_t beyond, bool& right) {
  const io::arrival said = co_await on.wait(beyond);
  right = said == io::arrival::data && io::testing::receive_cases::is_sent(on.data(), 0);
}
// Half a message, of which `early` bytes came before the wait and the others while it waits.
task<void> sends_halves(looking& on, net::tcp_stream& to, std::size_t early, std::size_t& first,
                        std::size_t& second) {
  co_await on.pause(milliseconds(10));
  first = on.held();
  co_await io::testing::receive_cases::sends(on, to, early, 1000);
  co_await on.pause(milliseconds(10));
  second = on.held();
  co_await io::testing::receive_cases::sends(on, to, 1000, 20'000);
}
task<void> half_a_message(looking& on, std::size_t early, std::size_t& first, std::size_t& second,
                          bool& right) {
  auto [a, b] = co_await on.connect();
  co_await io::testing::receive_cases::sends(on, a, 0, early);
  co_await on.pause(milliseconds(10));
  co_await when_all(waits_past(b, 19'999, right), sends_halves(on, a, early, first, second));
}
} // namespace

TEST_CASE("netstack: who waits with half a message holds no receive buffer") {
  for (const std::size_t early : {0u, 100u}) {
    looking on(1, sim::link_config{}, 1u << 20, 1u << 16);
    std::size_t first = 1, second = 1;
    bool right = false;
    CHECK(on.n.run(half_a_message(on, early, first, second, right), seconds(60)));
    CHECK_EQ(first, 0u);
    CHECK_EQ(second, 0u);
    CHECK(right);
  }
}

namespace {
// The sender has more than a window and waits; what opens the window brings the rest at once, and
// not with the next probe.
task<void> opens_at_once(looking& on, bool taking, bool& came) {
  auto [a, b] = co_await on.connect();
  for (int i = 0; i < 50; ++i) {
    lease some = on.buffer();
    (void)some.append(2000);
    (void)co_await io::write_all(a, std::move(some), {}, io::flush);
  }
  co_await on.pause(seconds(5));
  while (!b.data().empty()) {
    if (taking)
      (void)b.take(b.data().size());
    else
      b.consume(b.data().size());
  }
  co_await on.pause(milliseconds(1));
  came = !b.data().empty();
  a.abort();
  b.abort();
}
} // namespace

TEST_CASE("netstack: consuming and taking tell the sender of the room at once") {
  for (const bool taking : {false, true}) {
    looking on(1, {}, 65536, 1u << 18);
    bool came = false;
    CHECK(on.n.run(opens_at_once(on, taking, came), seconds(20)));
    CHECK(came);
  }
}

TEST_CASE("netstack: consuming more than there is stops the program") {
  CHECK(testing::panics_saying("bytes <= data().size()", [] {
    looking fixture;
    fixture.run(io::testing::receive_cases::consumes_too_much(fixture));
  }));
}
