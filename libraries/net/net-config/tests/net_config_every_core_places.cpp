// net::run_on_every_core of a machine without an operating system: what only one of the cores has
// (a UDP socket, the judgement of the address, the card), and what all have one supply of (ports).
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include <vtr/net_config/detail/core_card.hpp>
#include <vtr/net_config/every_core.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_cores.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::addr;

namespace {

const io::ipv4_address shop_address = addr(50); // the first that the DHCP server gives
io::ipv6_endpoint shop_at(std::uint16_t port) {
  return io::ipv6_endpoint(io::ipv4_endpoint(shop_address, port));
}

lease written(std::span<std::byte> room, std::size_t size) {
  lease made = lease::borrow(room);
  made.commit(static_cast<std::uint32_t>(size));
  return made;
}

struct shop {
  net::testing::office office;
  net::testing::office_cores board;
  net::stack& guest = office.add_machine(20);

  explicit shop(std::size_t cores, std::uint64_t seed = 1)
      : office(seed), board(office, cores, seed) {
    guest.configure({addr(20), 24, {}});
  }
  // Ten seconds after the start, when the machine has its address; the board is off afterwards.
  template <class Visit, class... Given>
  void visited_by(Visit visit, Given&... given) {
    office.loop.spawn([](shop& at, Visit does, Given&... with) -> task<void> {
      (void)co_await at.office.loop.sleep_for(10_s);
      co_await does(at, with...);
      at.board.switch_off();
    }(*this, visit, given...));
  }
};

// Datagrams of 1,700 bytes, each with its number in all of them.
constexpr std::size_t long_size = 1700;
lease numbered(std::span<std::byte> room, int number) {
  std::ranges::fill(room, std::byte(static_cast<std::uint8_t>(number)));
  return written(room, long_size);
}
struct heard {
  std::set<int> numbers;
  int broken = 0;
  io::ipv6_address link_local;
};
using shared_heard = sync::guarded<heard>;

task<void> hear_numbers(auto& net, shared_heard& all) {
  if (net.core().index() == 1) { // the machine to itself, from another core
    (void)co_await net.loop().sleep_for(9_s);
    auto from = net.bind({io::ipv6_address::any(), 0});
    std::array<std::byte, long_size> room;
    (void)co_await from.send_to(numbered(room, 200), {*net.own_address(), 5000});
  }
  if (net.core().index() != 3)
    co_return;
  (void)co_await net.loop().sleep_for(5_s); // it is known to be nobody else's then
  all.with([&](heard& it) { it.link_local = net.tcp_ip().ipv6_link_local(); });
  auto socket = net.bind({io::ipv6_address::any(), 5000});
  std::array<std::byte, 4096> room;
  while (true) {
    const auto got = co_await socket.receive_from(lease::borrow(room), net.core().stop());
    if (!got.status)
      co_return;
    const auto text = got.buffer.bytes();
    all.with([&](heard& it) {
      it.broken +=
          text.size() != long_size || std::ranges::count(text, text[0]) != long_size ? 1 : 0;
      it.numbers.insert(std::to_integer<int>(text[0]));
    });
  }
}

} // namespace

TEST_CASE("every core: a datagram of several frames is whole at the core with the socket") {
  for (const bool mixed : {false, true}) { // whether the frames change their order on the cable
    shop at(4);
    std::vector<net::stack*> guests{&at.guest};
    for (std::uint8_t i = 21; i < 26; ++i) {
      guests.push_back(&at.office.add_machine(i));
      guests.back()->configure({addr(i), 24, {}});
    }
    shared_heard all;
    int refused = 0, sent = 0;
    struct {
      std::vector<net::stack*>& guests;
      shared_heard& all;
      int &refused, &sent;
      bool mixed;
    } with{guests, all, refused, sent, mixed};
    at.visited_by(
        [](shop& it, auto& to) -> task<void> {
          const auto link_local = to.all.with([](heard& known) { return known.link_local; });
          std::array<std::byte, long_size> room;
          for (net::stack* const from : to.guests) {
            auto four = from->udp_connect({shop_address, 5000});
            auto six = from->udp6_bind(0);
            // Who asks for the address first loses frames meanwhile, on every machine.
            room[0] = std::byte{255};
            (void)co_await four.send_to(written(room, 1), {shop_address, 5000});
            (void)co_await six.send_to(written(room, 1), {link_local, 5000});
            (void)co_await it.office.loop.sleep_for(100_ms);
            if (to.mixed)
              it.office.network.seg.config().jitter = 2_ms;
            for (int i = 0; i < 3; ++i) {
              const auto one =
                  co_await four.send_to(numbered(room, ++to.sent), {shop_address, 5000});
              to.refused += one.status ? 0 : 1;
              (void)co_await six.send_to(numbered(room, ++to.sent), {link_local, 5000});
              (void)co_await it.office.loop.sleep_for(50_ms);
            }
          }
        },
        with);
    net::run_on_every_core(
        at.board, {.hostname = "shop"},
        [](auto& net, shared_heard& them) { return hear_numbers(net, them); }, all);
    const heard now = all.with([](heard& it) { return it; });
    CHECK_EQ(sent, 36);
    CHECK_EQ(refused, 0);
    CHECK_EQ(now.numbers.size(), 38u); // the machine's own too, and the short ones' 255
    CHECK_EQ(now.broken, 12);          // the short ones
    CHECK(now.numbers.contains(200));
  }
}

TEST_CASE("every core: a datagram of several frames to a port that nobody has is refused") {
  shop at(4);
  int refused = 0;
  at.visited_by(
      [](shop& it, int& no) -> task<void> {
        auto from = it.guest.udp_connect({shop_address, 5001});
        std::array<std::byte, long_size> room;
        for (int i = 0; i < 4; ++i) {
          const auto sent = co_await from.send_to(numbered(room, i), {shop_address, 5001});
          no += !sent.status && sent.status.error() == io::error::connection_refused ? 1 : 0;
          (void)co_await it.office.loop.sleep_for(2_s);
        }
      },
      refused);
  net::run_on_every_core(at.board, {.hostname = "shop"}, [](auto& net) -> task<void> {
    (void)co_await net.loop().sleep_for(60_s, net.core().stop());
  });
  CHECK(refused > 0);
}

// --- the address
// -------------------------------------------------------------------------------

namespace {

// ARP of a machine that says it has the shop's address.
std::array<std::byte, 60> claim() {
  std::array<std::byte, 60> frame{};
  std::size_t at = 0;
  for (const int one :
       {255, 255, 255, 255, 255, 255, 2, 9,  9, 9, 9,  9, 8, 6, 0, 1, 8, 0,  6, 4, 0,
        2,   2,   9,   9,   9,   9,   9, 10, 0, 0, 50, 2, 9, 9, 9, 9, 9, 10, 0, 0, 50})
    frame[at++] = std::byte(static_cast<std::uint8_t>(one));
  return frame;
}

} // namespace

TEST_CASE("every core: the first core alone judges whether the address is somebody else's") {
  shop at(4);
  sim::packet_port stranger(at.office.network.seg, io::mac_address{{2, 9, 9, 9, 9, 9}});
  at.visited_by(
      [](shop& it, sim::packet_port& from) -> task<void> {
        auto frame = claim();
        (void)from.try_transmit(written(frame, frame.size()));
        (void)co_await it.office.loop.sleep_for(1_s);
      },
      stranger);
  sync::guarded<std::array<std::uint64_t, 4>> conflicts;
  net::run_on_every_core(
      at.board, {.hostname = "shop"},
      [](auto& net, auto& all) -> task<void> {
        (void)co_await net.loop().sleep_for(60_s, net.core().stop());
        const std::uint64_t mine = net.tcp_ip().stats().address_conflicts;
        all.with([&](auto& of) { of[net.core().index()] = mine; });
      },
      conflicts);
  CHECK(conflicts.with([](const auto& of) { return of; }) ==
        std::array<std::uint64_t, 4>{1, 0, 0, 0});
}

TEST_CASE("every core: a core whose stack gives the address up has it again") {
  shop at(4);
  std::atomic<int> lost = 0, back = 0;
  net::run_on_every_core(
      at.board, {.hostname = "shop"},
      [](auto& net, std::atomic<int>& gone, std::atomic<int>& again) -> task<void> {
        if (net.core().index() != 2)
          co_return;
        while (!net.own_address())
          (void)co_await net.loop().sleep_for(100_ms);
        auto frame = claim();
        for (int i = 0; i < 2; ++i)
          net.tcp_ip().input(written(frame, frame.size()));
        gone += net.tcp_ip().address_lost() ? 1 : 0;
        (void)co_await net.loop().sleep_for(1_s);
        again += net.tcp_ip().interface().address == shop_address ? 1 : 0;
      },
      lost, back);
  CHECK_EQ(lost.load(), 1);
  CHECK_EQ(back.load(), 1);
}

// --- ports
// -------------------------------------------------------------------------------------

TEST_CASE("every core: a socket at any free port has one, whatever other cores have chosen") {
  shop at(4);
  std::atomic<int> had = 0, none = 0, wrong = 0;
  net::run_on_every_core(
      at.board, {.hostname = "shop", .limits = {.udp_sockets = 5000}},
      [](auto& net, std::atomic<int>& yes, std::atomic<int>& no,
         std::atomic<int>& strange) -> task<void> {
        std::vector<typename std::remove_cvref_t<decltype(net)>::socket_type> chosen;
        if (net.core().index() == 3) // all but ten of core 0's share
          for (std::uint32_t port = 49152; port < 65536 - 40; port += 4)
            chosen.push_back(net.bind({io::ipv6_address::any(), static_cast<std::uint16_t>(port)}));
        (void)co_await net.loop().sleep_for(1_s);
        if (net.core().first()) {
          std::vector<typename std::remove_cvref_t<decltype(net)>::socket_type> mine;
          try {
            while (mine.size() < 11) {
              mine.push_back(net.bind({io::ipv6_address::any(), 0}));
              const std::uint16_t port = mine.back().local_endpoint().port();
              strange += port % 4 != 0 || port < 65536 - 40 ? 1 : 0;
              ++yes;
            }
          } catch (const state_conflict& e) {
            no += e.is(errc::address_in_use) ? 1 : 0;
          }
        }
        (void)co_await net.loop().sleep_for(1_s);
      },
      had, none, wrong);
  CHECK_EQ(had.load(), 10);
  CHECK_EQ(none.load(), 1);
  CHECK_EQ(wrong.load(), 0);
}

TEST_CASE("every core: a listener that is opened again takes the place that it had") {
  shop at(2);
  std::atomic<int> rounds = 0;
  std::atomic<bool> over = false;
  // Four guests, since none has room for sixty connections.
  std::array<net::stack*, 4> guests{&at.guest};
  for (std::uint8_t i = 1; i < guests.size(); ++i) {
    guests[i] = &at.office.add_machine(static_cast<std::uint8_t>(20 + i));
    guests[i]->configure({addr(static_cast<std::uint8_t>(20 + i)), 24, {}});
  }
  at.office.loop.spawn([](shop& it, auto& from, std::atomic<bool>& end) -> task<void> {
    std::vector<net::tcp6_stream> open;
    while (!end) {
      (void)co_await it.office.loop.sleep_for(100_ms);
      try {
        if (auto line = co_await from[open.size() % from.size()]->tcp6_connect(shop_at(80)))
          open.push_back(std::move(*line));
      } catch (const failure&) { // nobody listens at the moment
      }
    }
  }(at, guests, over));
  net::run_on_every_core(
      at.board, {.hostname = "shop", .limits = {.connections = 200, .listeners = 4}},
      [](auto& net, std::atomic<int>& count, std::atomic<bool>& end) -> task<void> {
        if (!net.core().first())
          co_return;
        std::vector<typename std::remove_cvref_t<decltype(net)>::stream_type> held;
        for (int i = 0; i < 60; ++i) { // more than there are places
          auto door = net.listen({io::ipv6_address::any(), 80});
          auto one = co_await door.accept(net.core().stop());
          REQUIRE(one);
          held.push_back(std::move(*one));
          ++count;
        }
        CHECK(net.listen({io::ipv6_address::any(), 80}).most(60));
        end = true;
      },
      rounds, over);
  CHECK_EQ(rounds.load(), 60);
  at.office.run_for(5_s);
}

// --- the card
// ----------------------------------------------------------------------------------

namespace {

// A card that takes no frames until it does.
struct full_card {
  bool* full;
  int* taken;
  io::outcome<void> try_transmit(lease) {
    if (*full)
      return std::unexpected(io::error::no_buffer_space);
    ++*taken;
    return {};
  }
  [[nodiscard]] io::mac_address mac() const noexcept { return {}; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept { return {}; }
};
struct full_board {
  bool full = true;
  int taken = 0;
  full_card make_card(buffer_pool&) noexcept { return {&full, &taken}; }
};

} // namespace

TEST_CASE("every core: the first core sleeps while the card takes nothing, and then sends all") {
  net::detail::crew all(2, 4, {1, 2}, nullptr, [](void*, std::size_t) noexcept {});
  all.settle(2, {});
  full_board board;
  paged_buffer_pool<> frames{2048};
  net::detail::core_card<full_card> card(all, board, frames);
  time::instant now{1'000'000};
  const std::array<std::byte, 60> frame{};
  for (int i = 0; i < 3; ++i)
    REQUIRE(all.send(frame, 0));
  CHECK(!card.may_sleep()); // there is something to do
  (void)card.send_out(frames, true, now);
  CHECK(card.may_sleep());
  card.awake();
  CHECK(card.next_deadline() == now + 1_ms);
  now = now + 1_ms;
  CHECK(!card.send_out(frames, true, now)); // it looks again, and again a millisecond later
  CHECK(card.may_sleep());
  card.awake();
  CHECK(card.next_deadline() == now + 1_ms);
  board.full = false;
  now = now + 1_ms;
  (void)card.send_out(frames, true, now);
  CHECK_EQ(board.taken, 3);
  CHECK(card.next_deadline() == time::instant::max());
}

TEST_CASE("every core: a frame that was written for another network does not go out in this one") {
  net::detail::crew all(2, 4, {1, 2}, nullptr, [](void*, std::size_t) noexcept {});
  all.settle(2, {});
  full_board board;
  board.full = false;
  paged_buffer_pool<> frames{2048};
  net::detail::core_card<full_card> card(all, board, frames);
  net::detail::network_news now;
  now.network = 2;
  card.enters(now);
  const std::array<std::byte, 60> frame{};
  for (const std::uint32_t network : {1u, 2u, 1u})
    REQUIRE(all.send(frame, network));
  (void)card.send_out(frames, true, time::instant{1'000'000});
  CHECK_EQ(board.taken, 1);
}
