// net::run_on_every_core of a machine without an operating system: what only one of the cores has
// (a UDP socket, the judgement of the address, the card), and what all have one supply of (ports).
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/net/testing/shared_port_contract.hpp>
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

// --- a UDP port at which each core has a socket
// -------------------------------------------------------------------------------

namespace {

const io::ipv6_endpoint at_443(io::ipv6_address::any(), 443);

// What each core got there. A byte of 'c' in front ends the socket of the core that has it.
struct beside {
  std::array<int, 4> got{};
  int long_ones = 0;
  std::uint64_t lost = 0; // between the cores, at the end
};
using shared_beside = sync::guarded<beside>;

// Says to each sender which core it is; `late` comes to the port after the others.
task<void> says_its_number(auto& net, shared_beside& all, std::size_t late) {
  auto listener = net.listen(at_443);
  if (net.core().index() == late)
    (void)co_await net.loop().sleep_for(14_s);
  auto socket = net.bind_beside(listener);
  std::array<std::byte, 4096> room, out;
  while (true) {
    const auto got = co_await socket.receive_from(lease::borrow(room), net.core().stop());
    if (!got.status)
      break;
    all.with([&](beside& it) {
      ++it.got[net.core().index()];
      it.long_ones += got.buffer.size() > 1500 ? 1 : 0;
    });
    if (got.buffer.size() != 0 && got.buffer.bytes()[0] == std::byte{'c'})
      break;
    out[0] = std::byte(static_cast<std::uint8_t>('0' + net.core().index()));
    (void)co_await socket.send_to(written(out, 1), got.status->source);
  }
  socket.close();
  (void)co_await net.loop().sleep_for(1000_s, net.core().stop());
  if (net.core().first())
    all.with([&](beside& it) { it.lost = net.between_cores().lost; });
}
constexpr auto numbers = [](auto& net, shared_beside& all) { return says_its_number(net, all, 9); };

// One byte from this socket: the core that answered, 'x' when the machine refused it, '-' without
// an answer.
task<char> knock(shop& it, auto& from, char what = '?') {
  std::array<std::byte, 8> out{std::byte(static_cast<std::uint8_t>(what))}, in;
  (void)co_await from.send_to(written(out, 1), {shop_address, 443});
  io::cancel_source late;
  const exec::executor::deadline limit(it.office.loop, late, it.office.loop.now() + 1_s);
  const auto got = co_await from.receive_from(lease::borrow(in), late.token());
  if (!got.status)
    co_return got.status.error() == io::error::connection_refused ? 'x' : '-';
  co_return got.buffer.size() == 1 ? static_cast<char>(in[0]) : '!';
}

} // namespace

TEST_CASE("every core: a UDP port of all cores divides its senders, and each stays with one") {
  for (std::uint64_t seed = 1; seed <= 4; ++seed) {
    shop at(4, seed);
    shared_beside all;
    std::set<char> cores;
    int moved = 0;
    struct {
      std::set<char>& cores;
      int& moved;
    } with{cores, moved};
    at.visited_by(
        [](shop& it, auto& to) -> task<void> {
          for (int i = 0; i < 40; ++i) {
            auto from = it.guest.udp_connect({shop_address, 443});
            const char first = co_await knock(it, from);
            for (int again = 0; again < 3; ++again) {
              const char next = co_await knock(it, from);
              to.moved += next == first ? 0 : 1;
            }
            to.cores.insert(first);
          }
        },
        with);
    net::run_on_every_core(at.board, {.hostname = "shop"}, numbers, all);
    CHECK(cores == std::set<char>{'0', '1', '2', '3'});
    CHECK_EQ(moved, 0);
    CHECK_EQ(all.with([](beside& it) { return it.lost; }), 0u);
  }
}

TEST_CASE("every core: when one core closes its part of a UDP port, its senders come to another, "
          "and nobody else's move") {
  shop at(4);
  shared_beside all;
  std::string before, after;
  struct {
    std::string &before, &after;
  } with{before, after};
  at.visited_by(
      [](shop& it, auto& to) -> task<void> {
        using socket = decltype(it.guest.udp_connect({shop_address, 443}));
        std::vector<socket> guests;
        for (int i = 0; i < 15; ++i) { // the guest's stack has 16 sockets
          guests.push_back(it.guest.udp_connect({shop_address, 443}));
          to.before += co_await knock(it, guests.back());
        }
        const std::size_t its = to.before.find('2');
        REQUIRE(its != std::string::npos);
        (void)co_await knock(it, guests[its], 'c');
        for (socket& each : guests)
          to.after += co_await knock(it, each);
      },
      with);
  net::run_on_every_core(at.board, {.hostname = "shop"}, numbers, all);
  REQUIRE(after.size() == before.size());
  for (std::size_t i = 0; i < before.size(); ++i)
    CHECK_EQ(after[i], before[i] == '2' ? '3' : before[i]);
}

TEST_CASE("every core: while a core has no socket at a UDP port of all, the next one answers for "
          "it") {
  shop at(4);
  shared_beside all;
  std::string early, later;
  struct {
    std::string &early, &later;
  } with{early, later};
  at.visited_by(
      [](shop& it, auto& to) -> task<void> {
        for (std::string* const heard : {&to.early, &to.later}) {
          for (int i = 0; i < 40; ++i) {
            auto from = it.guest.udp_connect({shop_address, 443});
            *heard += co_await knock(it, from);
          }
          (void)co_await it.office.loop.sleep_for(10_s);
        }
      },
      with);
  net::run_on_every_core(
      at.board, {.hostname = "shop"},
      [](auto& net, shared_beside& them) { return says_its_number(net, them, 0); }, all);
  CHECK(std::set<char>(early.begin(), early.end()) == std::set<char>{'1', '2', '3'});
  CHECK(std::set<char>(later.begin(), later.end()) == std::set<char>{'0', '1', '2', '3'});
}

TEST_CASE("every core: a UDP port is one core's or all cores', whoever came first") {
  shop at(4);
  std::atomic<int> refused = 0, had = 0;
  net::run_on_every_core(
      at.board, {.hostname = "shop"},
      [](auto& net, std::atomic<int>& no, std::atomic<int>& yes) -> task<void> {
        const auto taken = [&](auto open) {
          try {
            auto made = open();
            ++yes;
          } catch (const state_conflict& e) {
            no += e.is(errc::address_in_use) ? 1 : 0;
          }
        };
        auto listener = net.listen(at_443);
        const bool one = net.core().index() == 1;
        const time::instant from = net.loop().now();
        const auto until = [&](time::duration then) { return net.loop().sleep_until(from + then); };
        {
          auto mine =
              net.bind({io::ipv6_address::any(), static_cast<std::uint16_t>(one ? 443 : 0)});
          (void)co_await until(1_s);
          taken([&] { return net.bind_beside(listener); }); // 4 are refused
          (void)co_await until(2_s);
        }
        (void)co_await until(3_s);
        {
          auto made = net.bind_beside(listener);
          auto moved = std::move(made);
          decltype(moved) beside;
          beside = std::move(moved); // it is one of several still
          (void)co_await until(4_s);
          taken([&] { return net.bind(at_443); });          // 4
          taken([&] { return net.bind_beside(listener); }); // 4: this core's stack has it
          (void)co_await until(5_s);
          if (!one) // while one core has its own, no other core has the port alone
            beside.close();
          (void)co_await until(6_s);
          taken([&] { return net.bind(at_443); }); // 4
          (void)co_await until(7_s);
        }
        (void)co_await until(8_s);
        if (one)
          taken([&] { return net.bind(at_443); }); // it is free
      },
      refused, had);
  CHECK_EQ(refused.load(), 16);
  CHECK_EQ(had.load(), 1);
}

TEST_CASE("every core: a UDP port of all cores from 49152 on is refused, but on one core") {
  for (const std::size_t cores : {1U, 4U}) {
    shop at(cores);
    std::atomic<int> refused = 0;
    net::run_on_every_core(
        at.board, {.hostname = "shop"},
        [](auto& net, std::atomic<int>& no) -> task<void> {
          for (const std::uint16_t port : {std::uint16_t{49151}, std::uint16_t{49152}})
            try {
              auto listener = net.listen({io::ipv6_address::any(), port});
              auto socket = net.bind_beside(listener);
              CHECK_EQ(socket.local_endpoint().port(), port);
            } catch (const invalid_argument&) {
              no += port == 49152 ? 1 : 100;
            }
          co_return;
        },
        refused);
    CHECK_EQ(refused.load(), cores == 1 ? 0 : 4);
  }
}

TEST_CASE("every core: a datagram in parts to a UDP port of all cores is lost and counted, and "
          "takes no other's place") {
  shop at(4);
  // Parts change their order on the cable, so that many come before their first.
  shared_beside all;
  shared_heard others;
  at.visited_by([](shop& it) -> task<void> {
    auto to_all = it.guest.udp_connect({shop_address, 443});
    auto to_one = it.guest.udp_connect({shop_address, 5000});
    std::array<std::byte, long_size> room, more;
    room[0] = std::byte{255};
    (void)co_await to_one.send_to(written(room, 1), {shop_address, 5000});
    (void)co_await it.office.loop.sleep_for(100_ms);
    it.office.network.seg.config().jitter = 2_ms;
    for (int i = 0; i < 20; ++i) {
      for (int j = 0; j < 10; ++j) // more than there are places for parts that come early
        (void)co_await to_all.send_to(numbered(more, 7), {shop_address, 443});
      (void)co_await it.office.loop.sleep_for(20_ms);
      (void)co_await to_one.send_to(numbered(room, i), {shop_address, 5000});
      (void)co_await it.office.loop.sleep_for(20_ms);
    }
  });
  net::run_on_every_core(
      at.board, {.hostname = "shop"},
      [](auto& net, shared_beside& them, shared_heard& numbers_of) -> task<void> {
        co_await when_all(says_its_number(net, them, 9), hear_numbers(net, numbers_of));
      },
      all, others);
  const beside there = all.with([](beside& it) { return it; });
  CHECK_EQ(there.long_ones, 0);
  CHECK_EQ(there.lost, 400u); // two parts of each
  const heard now = others.with([](heard& it) { return it; });
  for (int i = 0; i < 20; ++i)
    CHECK(now.numbers.contains(i));
}

TEST_CASE("every core: a UDP port of all cores passes the contract suite") {
  for (const std::size_t cores : {2U, 4U}) {
    const auto run = [cores](auto program, auto& shared) {
      shop at(cores);
      net::run_on_every_core(at.board, {.hostname = "shop"}, program, shared);
    };
    for (const char* const name : net::testing::shared_port_case_names) {
      const auto report = net::testing::run_shared_port_case(run, name);
      if (!report.ok())
        std::printf("%s on %zu cores: %s\n", name, cores, report.expr);
      CHECK(report.ok());
    }
  }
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
  std::vector<std::size_t>* sizes;
  io::outcome<void> try_transmit(lease frame) {
    if (*full)
      return std::unexpected(io::error::no_buffer_space);
    ++*taken;
    sizes->push_back(frame.size());
    return {};
  }
  [[nodiscard]] io::mac_address mac() const noexcept { return {}; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept { return {}; }
};
struct full_board {
  bool full = true;
  int taken = 0;
  std::vector<std::size_t> sizes{};
  full_card make_card(buffer_pool&) noexcept { return {&full, &taken, &sizes}; }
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

TEST_CASE("every core: before each frame of the first core goes one of each other core") {
  net::detail::crew all(4, 4, {1, 2}, nullptr, [](void*, std::size_t) noexcept {});
  all.settle(4, {});
  full_board board;
  board.full = false;
  paged_buffer_pool<> frames{2048};
  net::detail::core_card<full_card> card(all, board, frames);
  const std::array<std::byte, 100> bytes{};
  const auto own = [&] {
    lease frame = frames.try_acquire();
    frame.clear();
    (void)frame.append(100);
    return card.try_transmit(std::move(frame)).has_value();
  };
  const time::instant now{1'000'000};
  (void)card.send_out(frames, true, now);
  for (std::size_t i = 0; i < 7; ++i) // while the first core is in one long turn
    REQUIRE(all.send(std::span(bytes).first(60 + i), 0));
  CHECK(own());
  CHECK(own());
  CHECK(board.sizes == std::vector<std::size_t>{60, 61, 62, 100, 63, 64, 65, 100});
  board.full = true; // the last one waits, and is tried again at the next turn
  CHECK(!own());
  CHECK(card.next_deadline() <= now);
  board.full = false;
  CHECK(own());
  (void)card.send_out(frames, true, now);
  board.sizes.erase(board.sizes.begin(), board.sizes.begin() + 8);
  CHECK(board.sizes == std::vector<std::size_t>{100, 66});
  CHECK_EQ(all.counts().lost, 0u);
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
