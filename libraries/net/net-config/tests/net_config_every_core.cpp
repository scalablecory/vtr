// net::run_on_every_core of a machine without an operating system (vtr/net_config/every_core.hpp):
// to the network the cores are one machine, and to the program each has a whole network.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/testing/network_contract.hpp>
#include <vtr/net/together.hpp>
#include <vtr/net_config/every_core.hpp>
#include <vtr/net_config/testing/core_contract.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_cores.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::addr;

namespace {

constexpr std::uint16_t shop_port = 80;
const io::ipv6_endpoint anywhere(io::ipv6_address::any(), shop_port);
const io::ipv4_address shop_address = addr(50); // the first that the DHCP server gives

// The first `size` bytes of `room`, as they are.
lease written(std::span<std::byte> room, std::size_t size) {
  lease made = lease::borrow(room);
  made.commit(static_cast<std::uint32_t>(size));
  return made;
}

// Tells who comes which core it is.
task<void> tell_core(auto guest, char digit) {
  std::array<std::byte, 1> room{std::byte(digit)};
  try {
    (void)co_await guest.write(written(room, 1), {}, io::write_option::flush);
    guest.shutdown_write();
  } catch (const failure&) { // the guest is gone
  }
}
char digit_of(auto& net) { return static_cast<char>('0' + net.core().index()); }
task<void> answer_at(auto& net, auto door) {
  while (true) {
    auto guest = co_await door.accept(net.core().stop());
    if (!guest)
      co_return;
    net.loop().spawn(tell_core(std::move(*guest), digit_of(net)));
  }
}
task<void> answer(auto& net) { return answer_at(net, net.listen(anywhere)); }
constexpr auto answers = [](auto& net) { return answer(net); };

// What one connection to the shop read, from another machine; '-' for none.
task<char> ask(net::stack& from, io::ipv6_endpoint shop) {
  try {
    auto line = co_await from.tcp6_connect(shop);
    if (!line)
      co_return '-';
    std::array<std::byte, 8> room;
    const auto got = co_await line->read(lease::borrow(room));
    co_return got.status && *got.status == 1 ? static_cast<char>(room[0]) : '-';
  } catch (const failure&) {
    co_return '-';
  }
}
task<std::string> ask_often(net::stack& from, io::ipv6_endpoint shop, int times) {
  std::string heard;
  for (int i = 0; i < times; ++i)
    heard += co_await ask(from, shop);
  co_return heard;
}
io::ipv6_endpoint shop_at(std::uint16_t port = shop_port) {
  return io::ipv6_endpoint(io::ipv4_endpoint(shop_address, port));
}
std::set<char> each_of(const std::string& text) { return {text.begin(), text.end()}; }
const std::set<char> all_four{'0', '1', '2', '3'};

struct shop {
  explicit shop(std::size_t cores, std::uint64_t seed = 1, std::size_t answering = 64)
      : office(seed), board(office, cores, seed, answering) {
    guest.configure({addr(20), 24, {}});
  }
  net::testing::office office;
  net::testing::office_cores board;
  net::stack& guest = office.add_machine(20);

  // Ten seconds after the start, when the machine has its address; the board is off afterwards.
  // `visit(shop, given...)` is a coroutine.
  template <class Visit, class... Given>
  void visited_by(Visit visit, Given&... given) {
    office.loop.spawn([](shop& at, Visit does, Given&... with) -> task<void> {
      (void)co_await at.office.loop.sleep_for(10_s);
      co_await does(at, with...);
      at.board.switch_off();
    }(*this, visit, given...));
  }
  template <class Program, class... Given>
  void open(Program program, Given&&... given) {
    net::run_on_every_core(board, {.hostname = "shop"}, program, std::forward<Given>(given)...);
  }
};

} // namespace

// --- one machine to the network
// ----------------------------------------------------------------

TEST_CASE("every core: each of four answers at one address and one port, with one lease") {
  for (std::uint64_t seed = 1; seed <= 4; ++seed) {
    shop at(4, seed);
    std::string who;
    at.visited_by(
        [](shop& it, std::string& heard) -> task<void> {
          heard = co_await ask_often(it.guest, shop_at(), 60);
        },
        who);
    at.open(answers);
    CHECK_EQ(who.size(), 60u);
    CHECK(each_of(who) == all_four);
    CHECK_EQ(at.office.dhcp.discovers, 1u);
    CHECK_EQ(at.office.dhcp.requests, 1u);
    CHECK_EQ(at.office.dhcp.releases, 1u);
    CHECK_EQ(at.office.dhcp.declines, 0u);
  }
}

TEST_CASE("every core: a ping has one answer, and a closed port one refusal") {
  shop at(4);
  struct {
    int answered = 0, refused = 0;
  } seen;
  at.visited_by(
      [](shop& it, auto& saw) -> task<void> {
        for (std::uint16_t i = 0; i < 8; ++i) {
          const auto back = co_await it.guest.ping(shop_address, 7, i, {});
          saw.answered += back.status ? 1 : 0;
          try {
            (void)co_await it.guest.tcp6_connect(shop_at(81));
          } catch (const failure& failed) {
            saw.refused += failed.is(errc::connection_refused) ? 1 : 0;
          }
        }
      },
      seen);
  at.open([](auto& net) -> task<void> {
    co_await answer(net);
    // Each of the eight that no core knew is one stray.
    CHECK_EQ(net.between_cores().strays, 8u);
    CHECK_EQ(net.between_cores().lost, 0u);
  });
  CHECK_EQ(seen.answered, 8);
  CHECK_EQ(seen.refused, 8);
}

TEST_CASE("every core: with IPv6 from a router or its server all have the one address") {
  using router = net::testing::office::router;
  for (const router says : {router::prefix, router::managed}) {
    shop at(4);
    at.office.router6 = says;
    sync::guarded<std::vector<io::ipv6_address>> own;
    std::string who;
    at.guest.add_ipv6_address(io::ipv6_address::from_groups(
        0x2001, 0xdb8, 0, says == router::prefix ? 1 : 0, 0, 0, 0, 0x20));
    struct {
      sync::guarded<std::vector<io::ipv6_address>>& own;
      std::string& who;
    } with{own, who};
    at.visited_by(
        [](shop& it, auto& to) -> task<void> {
          (void)co_await it.office.loop.sleep_for(5_s);
          const auto all = to.own.with([](const auto& known) { return known; });
          CHECK_EQ(all.size(), 4u);
          if (all.empty())
            co_return;
          CHECK(std::ranges::all_of(all, [&](const auto& one) { return one == all[0]; }));
          to.who = co_await ask_often(it.guest, {all[0], shop_port}, 40);
        },
        with);
    at.open(
        [](auto& net, auto& known) -> task<void> {
          while (net.ipv6().now().address.is_any())
            (void)co_await net.loop().sleep_for(100_ms);
          // This core's own stack can use what it is told.
          const auto* const here = net.tcp_ip().find_ipv6_address(net.ipv6().now().address);
          CHECK(here != nullptr && here->usable());
          known.with([&](auto& all) { all.push_back(net.ipv6().now().address); });
          co_await answer(net);
        },
        own);
    CHECK(each_of(who) == all_four);
  }
}

TEST_CASE("every core: a cable that is put into another network gives all of them its address") {
  shop at(4);
  std::string before, after;
  sync::guarded<net::testing::pluggable_card*> card(nullptr);
  struct {
    std::string &before, &after;
    sync::guarded<net::testing::pluggable_card*>& card;
  } all{before, after, card};
  at.visited_by(
      [](shop& it, auto& to) -> task<void> {
        to.before = co_await ask_often(it.guest, shop_at(), 30);
        to.card.with([](auto* there) { there->unplug(); });
        (void)co_await it.office.loop.sleep_for(20_s);
        it.office.dhcp.next = addr(60);
        it.office.dhcp.now = net::testing::manner::refuses; // of what it had before
        to.card.with([](auto* there) { there->plug_in(); });
        (void)co_await it.office.loop.sleep_for(3_s);
        it.office.dhcp.now = net::testing::manner::honest;
        (void)co_await it.office.loop.sleep_for(60_s);
        to.after =
            co_await ask_often(it.guest, io::ipv6_endpoint(io::ipv4_endpoint(addr(60), 80)), 30);
      },
      all);
  at.open(
      [](auto& net, auto& there) -> task<void> {
        if (net.core().first())
          there.with([&](auto*& its) { its = &net.card().itself(); });
        co_await answer(net);
      },
      card);
  CHECK(each_of(before) == all_four);
  CHECK(each_of(after) == all_four);
}

// --- a whole network to each core
// ----------------------------------------------------------------

TEST_CASE("every core: each one's network keeps the contract of a network, at the same time") {
  using contract = net::testing::core_contract;
  for (const std::size_t cores : {std::size_t{1}, std::size_t{4}}) {
    shop at(cores);
    std::atomic<std::size_t> held = 0;
    at.open(
        [](auto&, contract& ran, std::atomic<std::size_t>& all) -> task<void> {
          all += ran.held;
          co_return;
        },
        net::one_each<contract>(), held);
    CHECK_EQ(held.load(), cores * std::size(net::testing::network_case_names));
  }
}

TEST_CASE("every core: what a core opens has its answers there, by name too") {
  shop at(4);
  at.office.name_server.hosts[1] = {.name = "lab.example", .address = addr(77)};
  net::stack& lab = at.office.add_machine(77);
  io::cancel_source close;
  at.office.loop.spawn([](net::stack& on, io::cancel_token stop) -> task<void> {
    auto door = on.tcp6_listen(7001);
    while (auto guest = co_await door.accept(stop))
      co_await tell_core(std::move(*guest), 'x');
  }(lab, close.token()));
  std::atomic<int> right = 0;
  at.open(
      [](auto& net, std::atomic<int>& good) -> task<void> {
        auto names = net.resolver();
        for (int i = 0; i < 10; ++i) {
          auto line = co_await net::connect(net, names, "lab.example", 7001);
          std::array<std::byte, 4> room;
          const auto got = co_await line.read(lease::borrow(room));
          good += got.status && *got.status == 1 && room[0] == std::byte{'x'} ? 1 : 0;
        }
      },
      right);
  close.request_cancel();
  CHECK_EQ(right.load(), 40);
}

TEST_CASE("every core: one core serves the others over the machine's own address") {
  shop at(4);
  std::atomic<int> right = 0;
  at.open(
      [](auto& net, std::atomic<int>& good) -> task<void> {
        while (!net.own_address())
          (void)co_await net.loop().sleep_for(100_ms);
        if (net.core().index() == 2)
          co_return co_await answer(net);
        (void)co_await net.loop().sleep_for(1_s); // it listens then
        for (int i = 0; i < 5; ++i) {
          auto line = co_await net.connect({*net.own_address(), shop_port});
          REQUIRE(line);
          std::array<std::byte, 4> room;
          const auto got = co_await line->read(lease::borrow(room));
          good += got.status && *got.status == 1 && room[0] == std::byte{'2'} ? 1 : 0;
        }
        if (good == 15)
          net.core().end_all();
      },
      right);
  CHECK_EQ(right.load(), 15);
}

TEST_CASE("every core: a UDP port has one socket on the machine, until it is closed") {
  shop at(4);
  std::atomic<int> taken = 0, free = 0, others = 0;
  at.open(
      [](auto& net, std::atomic<int>& no, std::atomic<int>& yes,
         std::atomic<int>& own) -> task<void> {
        const io::ipv6_endpoint there(io::ipv6_address::any(), 5000);
        if (net.core().index() == 1) {
          auto mine = net.bind(there);
          (void)co_await net.loop().sleep_for(2_s);
          mine.close();
          (void)co_await net.loop().sleep_for(5_s); // the closed one is still there
          co_return;
        }
        (void)co_await net.loop().sleep_for(1_s);
        try {
          (void)net.bind(there);
        } catch (const state_conflict& e) {
          no += e.is(errc::address_in_use) ? 1 : 0;
        }
        own += net.bind({io::ipv6_address::any(), 0}).local_endpoint().port() != 0 ? 1 : 0;
        if (net.core().index() != 3)
          co_return;
        (void)co_await net.loop().sleep_for(2_s);
        auto now_mine = net.bind(there);
        yes += now_mine.local_endpoint().port() == 5000 ? 1 : 0;
      },
      taken, free, others);
  CHECK_EQ(taken.load(), 3);
  CHECK_EQ(others.load(), 3);
  CHECK_EQ(free.load(), 1);
}

TEST_CASE("every core: a datagram finds the core with the socket, and one to a group too") {
  shop at(4);
  at.visited_by([](shop& it) -> task<void> {
    const auto group = io::ipv4_address::from_octets(224, 0, 1, 200);
    auto from = it.guest.udp_bind(0);
    for (const io::ipv4_address to : {shop_address, group})
      for (int i = 0; i < 5; ++i) {
        std::array<std::byte, 1> room{std::byte{'?'}};
        (void)co_await from.send_to(written(room, 1), {to, 5000});
      }
    (void)co_await it.office.loop.sleep_for(1_s);
  });
  std::atomic<int> heard = 0;
  at.open(
      [](auto& net, std::atomic<int>& count) -> task<void> {
        if (net.core().index() != 3)
          co_return;
        net.tcp_ip().join_group(io::ipv4_address::from_octets(224, 0, 1, 200));
        auto socket = net.bind({io::ipv6_address::any(), 5000});
        std::array<std::byte, 16> room;
        while (true) {
          const auto got = co_await socket.receive_from(lease::borrow(room), net.core().stop());
          if (!got.status)
            co_return;
          ++count;
        }
      },
      heard);
  CHECK_EQ(heard.load(), 10);
}

TEST_CASE("every core: a ping from any one of them has its answer") {
  shop at(4);
  std::atomic<int> answered = 0;
  at.open(
      [](auto& net, std::atomic<int>& count) -> task<void> {
        while (!net.own_address())
          (void)co_await net.loop().sleep_for(100_ms);
        const auto number = static_cast<std::uint16_t>(net.core().index());
        io::cancel_source late;
        const exec::executor::deadline limit(net.loop(), late, net.loop().now() + 5_s);
        const auto back = co_await net.tcp_ip().ping(addr(20), 9, number, {}, late.token());
        count += back.status ? 1 : 0;
      },
      answered);
  CHECK_EQ(answered.load(), 4);
}

// --- ports that all listen at
// ----------------------------------------------------------------

TEST_CASE("every core: the first listener of each at a free port is one port, the second another") {
  shop at(4);
  sync::guarded<std::vector<std::uint16_t>> first, second;
  std::string who;
  struct {
    sync::guarded<std::vector<std::uint16_t>>& ports;
    std::string& who;
  } with{first, who};
  at.visited_by(
      [](shop& it, auto& to) -> task<void> {
        const auto port = to.ports.with([](const auto& all) { return all.at(0); });
        to.who = co_await ask_often(it.guest, shop_at(port), 40);
      },
      with);
  at.open(
      [](auto& net, auto& ones, auto& others) -> task<void> {
        const io::ipv6_endpoint free(io::ipv6_address::any(), 0);
        auto door = net.listen(free);
        auto other = net.listen(free);
        ones.with([&](auto& all) { all.push_back(door.local_endpoint().port()); });
        others.with([&](auto& all) { all.push_back(other.local_endpoint().port()); });
        co_await answer_at(net, std::move(door));
      },
      first, second);
  const auto ones = first.with([](const auto& all) { return all; });
  const auto others = second.with([](const auto& all) { return all; });
  REQUIRE(ones.size() == 4 && others.size() == 4);
  CHECK(std::ranges::count(ones, ones[0]) == 4 && std::ranges::count(others, others[0]) == 4);
  CHECK(ones[0] != others[0]);
  CHECK(ones[0] >= 32768 && ones[0] < 49152);
  CHECK(each_of(who) == all_four);
}

TEST_CASE("every core: a listener's most counts the connections of all cores") {
  shop at(4);
  std::string who;
  at.visited_by(
      [](shop& it, std::string& heard) -> task<void> {
        std::vector<net::tcp6_stream> open;
        for (int i = 0; i < 8; ++i) {
          auto line = co_await it.guest.tcp6_connect(shop_at());
          REQUIRE(line);
          std::array<std::byte, 4> room;
          const auto got = co_await line->read(lease::borrow(room));
          heard += got.status && *got.status == 1 ? static_cast<char>(room[0]) : '-';
          open.push_back(std::move(*line));
        }
        for (auto& each : open)
          each.close();
        (void)co_await it.office.loop.sleep_for(1_s);
        heard += co_await ask(it.guest, shop_at()); // there is room again
      },
      who);
  at.open([](auto& net) -> task<void> {
    auto door = net.listen(anywhere);
    CHECK(door.most(5));
    while (auto guest = co_await door.accept(net.core().stop()))
      net.loop().spawn([](auto line, exec::executor& loop) -> task<void> {
        std::array<std::byte, 4> room{std::byte(line.one_too_many() ? 'n' : 'y')};
        (void)co_await line.write(written(room, 1), {}, io::write_option::flush);
        if (line.one_too_many())
          co_return;
        (void)co_await line.read(lease::borrow(room)); // until the guest goes
        (void)loop;
      }(std::move(*guest), net.loop()));
  });
  CHECK_EQ(who, "yyyyynnny");
}

TEST_CASE("every core: a port that cannot be had is told once, and an object at one is shared") {
  shop at(4);
  std::atomic<int> told = 0, heard_before = 0, made = 0, used = 0;
  struct ledger {
    explicit ledger(std::size_t cores) : of(cores) {}
    std::size_t of;
    std::atomic<int> lines = 0;
  };
  at.open(
      [](auto& net, std::atomic<int>& first, std::atomic<int>& later, std::atomic<int>& all_of,
         std::atomic<int>& lines) -> task<void> {
        auto door = net.listen(anywhere);
        try {
          (void)net.listen(anywhere); // this core has it
        } catch (const state_conflict& e) {
          CHECK(e.is(errc::address_in_use));
          ++(net.core().failed_elsewhere() ? later : first);
        }
        net::together<ledger> one(door);
        ++one->lines;
        all_of += one->of == 4 ? 1 : 0;
        (void)co_await net.loop().sleep_for(1_s);
        lines += one->lines == 4 ? 1 : 0;
      },
      told, heard_before, made, used);
  CHECK_EQ(told.load(), 1);
  CHECK_EQ(heard_before.load(), 3);
  CHECK_EQ(made.load(), 4);
  CHECK_EQ(used.load(), 4);
}

// --- the end
// ----------------------------------------------------------------

TEST_CASE("every core: what one of them throws stops the others and is thrown by the call") {
  for (std::size_t which = 0; which < 4; ++which) {
    shop at(4);
    std::atomic<int> stopped = 0;
    std::string thrown;
    const std::size_t fails = which;
    try {
      at.open(
          [](auto& net, const std::size_t& bad, std::atomic<int>& count) -> task<void> {
            if (net.core().index() == bad) {
              (void)co_await net.loop().sleep_for(1_s);
              throw std::runtime_error("no bread today");
            }
            co_await answer(net);
            ++count;
          },
          fails, stopped);
    } catch (const std::runtime_error& e) {
      thrown = e.what();
    }
    CHECK_EQ(thrown, "no bread today");
    CHECK_EQ(stopped.load(), 3);
  }
}

TEST_CASE("every core: a failure of vtr's comes from another core with its kind and code") {
  shop at(3);
  bool right = false;
  try {
    at.open([](auto& net) -> task<void> {
      if (net.core().index() == 2)
        raise<state_conflict>(errc::not_found);
      co_await answer(net);
    });
  } catch (const state_conflict& e) {
    right = e.is(errc::not_found);
  }
  CHECK(right);
}

TEST_CASE("every core: core 0 works for the others after its own program has ended") {
  shop at(4);
  std::string who;
  at.visited_by(
      [](shop& it, std::string& heard) -> task<void> {
        heard = co_await ask_often(it.guest, shop_at(), 30);
      },
      who);
  at.open([](auto& net) -> task<void> {
    if (!net.core().first())
      co_await answer(net);
  });
  CHECK(each_of(who) == (std::set<char>{'1', '2', '3'}));
}

TEST_CASE("every core: a core that does not end after the stop is named once") {
  shop at(3);
  at.open([](auto& net) -> task<void> {
    net.core().end_all();
    if (net.core().index() == 2)
      (void)co_await net.loop().sleep_for(12_s);
  });
  const auto& told = at.board.told();
  CHECK_EQ(told.size(), 1u);
  CHECK_EQ(told.empty() ? "" : told[0],
           "net::run_on_every_core: core 02 has not ended yet, 5 s after the stop");
}

TEST_CASE("every core: who still waits for the stop when a network ends is told") {
  struct waiting : io::cancel_registration {
    bool told = false;
  };
  sync::guarded<waiting> outside; // it lives longer than the network
  shop at(1);
  at.open(
      [](auto& net, sync::guarded<waiting>& who) -> task<void> {
        who.with([&](waiting& its) {
          CHECK(
              net.core().stop().register_callback(its, [](io::cancel_registration* self) noexcept {
                static_cast<waiting*>(self)->told = true;
              }));
        });
        co_return;
      },
      outside);
  CHECK(outside.with([](const waiting& its) { return its.told; }));
}

TEST_CASE("every core: it runs on those that are there, on at most so many, and on one") {
  const auto count = [](shop& at, std::size_t most) {
    std::atomic<int> ran = 0, right = 0;
    net::run_on_every_core(
        net::at_most{most}, at.board, {},
        [](auto& net, std::atomic<int>& each, std::atomic<int>& good) -> task<void> {
          ++each;
          (void)co_await net.loop().sleep_for(1_s);
          good += net.core().count() == static_cast<std::size_t>(each.load()) ? 1 : 0;
        },
        ran, right);
    CHECK_EQ(ran.load(), right.load());
    return ran.load();
  };
  shop four(4);
  CHECK_EQ(count(four, 9), 4);
  CHECK_EQ(count(four, 3), 3); // a second time, too
  CHECK_EQ(count(four, 1), 1);
  shop two_answer(4, 1, 2);
  CHECK_EQ(count(two_answer, 4), 2);
  bool refused = false;
  try {
    (void)count(four, 0);
  } catch (const invalid_argument&) {
    refused = true;
  }
  CHECK(refused);
}
