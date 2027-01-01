// A program on every processor of a machine on the simulated Hyper-V host, each with a channel of
// the network adapter for its own connections (hv::lanes_board, decision 0292): with as many
// channels as cores and with fewer, an adapter that is replaced, one program after another, and
// what a host does that takes its time or never answers.
#include "lanes_shop.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/hyperv_board/testing/board.hpp>
#include <vtr/net/testing/network_contract.hpp>
#include <vtr/net_config/every_core.hpp>
#include <vtr/net_config/testing/core_contract.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/with_cores.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
namespace hv = vtr::hyperv;

namespace {

using board_type = net::testing::with_cores<hv::testing::lanes_board>;
static_assert(net::many_core_board<board_type>);
static_assert(net::detail::spreading_card<board_type::card_type>);
static_assert(!net::detail::spreading_card<hv::network_adapter>);

struct pc {
  using shared_by_threads = void; // the cores take turns here
  net::testing::office office;
  board_type board;
  net::stack& guest = office.add_machine(20);
  explicit pc(std::size_t cores, std::uint32_t channels = 8, std::uint64_t seed = 1)
      : board(net::testing::cores_there{.count = cores, .seed = seed}, office) {
    board.adapter().most_further = channels - 1;
    guest.configure({net::testing::addr(20), 24, {}});
  }
};

using namespace lanes;
void open(pc& at, shop& it) { open_shop(at.board, it); }

} // namespace

TEST_CASE("board lanes: each core answers on its own channel, with 2, 3, 4 and 8 cores") {
  for (const std::size_t cores : {2u, 3u, 4u, 8u}) {
    pc at(cores);
    shop it;
    std::string who;
    at.office.loop.spawn([](pc& there, shop& to, std::string& out) -> task<void> {
      (void)co_await there.office.loop.sleep_for(10_s);
      out = co_await who_answers(there.guest, address_of(to), 80);
      there.board.power.ask();
    }(at, it, who));
    open(at, it);
    CHECK_EQ(cores_of(who), all_of(cores));
    CHECK_EQ(it.ended.load(), static_cast<int>(cores));
    const std::set<std::uint32_t> used(at.board.adapter().sent_on.begin(),
                                       at.board.adapter().sent_on.end());
    CHECK_EQ(used.size(), cores);
    for (std::size_t core = 0; core < cores; ++core)
      CHECK(at.board.card().frames_of(core) > 80);
  }
}

TEST_CASE("board lanes: the answers to what a core asks come on its own channel") {
  for (const std::size_t cores : {2u, 3u, 4u, 8u}) {
    pc at(cores);
    at.office.loop.spawn([](pc& there) -> task<void> { // a database for every core
      auto door = there.guest.tcp6_listen(door_port);
      while (auto one = co_await door.accept())
        there.office.loop.spawn(echo(std::move(*one), 'd'));
    }(at));
    std::atomic<int> answered = 0;
    std::atomic<std::uint64_t> before = 0, after = 0;
    net::run_on_every_core(
        at.board, {.hostname = "pc"},
        [](auto& net, std::atomic<int>& right, std::atomic<std::uint64_t>& first,
           std::atomic<std::uint64_t>& last) -> task<void> {
          (void)co_await net.loop().sleep_for(10_s);
          if (net.core().index() == 0)
            first = net.between_cores().passed;
          for (int i = 0; i < 20; ++i) {
            auto line = co_await net.connect(
                io::ipv6_endpoint(io::ipv4_endpoint(net::testing::addr(20), door_port)));
            if (!line)
              continue;
            std::vector<std::byte> room(2000);
            line->shutdown_write();
            const auto got = co_await line->read(lease::borrow(room));
            if (got.status && *got.status == 1 && room[0] == std::byte('d'))
              ++right;
          }
          (void)co_await net.loop().sleep_for(5_s);
          if (net.core().index() == 0) {
            last = net.between_cores().passed;
            net.core().end_all();
          }
        },
        answered, before, after);
    CHECK_EQ(answered.load(), static_cast<int>(20 * cores));
    // Four frames or more came for each of the 20. What was passed is what is for all: each core
    // asks for the guest's hardware address, and each answer goes to all others.
    CHECK(after.load() - before.load() <= cores * cores);
  }
}

TEST_CASE("board lanes: each processor's network keeps the contract of a network") {
  pc at(4);
  std::atomic<std::size_t> held = 0;
  net::run_on_every_core(
      at.board, {.hostname = "pc"},
      [](auto&, net::testing::core_contract& ran, std::atomic<std::size_t>& all) -> task<void> {
        all += ran.held;
        co_return;
      },
      net::one_each<net::testing::core_contract>(), held);
  CHECK_EQ(held.load(), 4 * std::size(net::testing::network_case_names));
}

TEST_CASE("board lanes: the next adapter, with fewer channels or more, serves every core too") {
  for (std::uint64_t seed = 1; seed <= 6; ++seed) {
    const bool more = seed % 2 == 0;
    pc at(4, more ? 2 : 4, seed);
    shop it;
    std::string before, after;
    at.office.loop.spawn([](pc& there, shop& to, bool then_more, std::string& first,
                            std::string& second) -> task<void> {
      (void)co_await there.office.loop.sleep_for(10_s);
      first = co_await who_answers(there.guest, address_of(to), 40);
      there.board.take_adapter();
      (void)co_await there.office.loop.sleep_for(2_s);
      there.board.add_adapter();
      there.board.adapter().most_further = then_more ? 3 : 1;
      (void)co_await there.office.loop.sleep_for(20_s);
      second = co_await who_answers(there.guest, address_of(to), 40);
      CHECK_EQ(there.board.card().driver().further_channels(), then_more ? 3u : 1u);
      there.board.power.ask();
    }(at, it, more, before, after));
    open(at, it);
    CHECK_EQ(cores_of(before), all_of(4));
    CHECK_EQ(cores_of(after), all_of(4));
    CHECK_EQ(at.board.card().adapters(), std::uint64_t{2});
  }
}

TEST_CASE("board lanes: a datagram to a group reaches each core that listens to it") {
  pc at(4);
  constexpr int guests = 24;
  constexpr auto group = io::ipv4_address::from_octets(224, 0, 1, 200);
  at.office.loop.spawn([](pc& there, io::ipv4_address to) -> task<void> {
    (void)co_await there.office.loop.sleep_for(10_s);
    for (int i = 0; i < guests; ++i) { // each from a port of its own, so on any channel
      auto from = there.guest.udp_bind(0);
      std::array<std::byte, 1> room{std::byte{'?'}};
      auto said = lease::borrow(room);
      said.commit(1);
      (void)co_await from.send_to(std::move(said), {to, 5000});
      (void)co_await there.office.loop.sleep_for(10_ms);
    }
    (void)co_await there.office.loop.sleep_for(1_s);
    there.board.power.ask();
  }(at, group));
  std::array<std::atomic<int>, 4> heard{};
  net::run_on_every_core(
      at.board, {.hostname = "pc"},
      [](auto& net, const io::ipv4_address& to, std::atomic<int>& first, std::atomic<int>& second,
         std::atomic<int>& third) -> task<void> {
        const std::size_t core = net.core().index();
        if (core == 1) // it has the port, and is not in the group
          (void)co_await net.loop().sleep_until(time::instant::max(), net.core().stop());
        if (core == 1)
          co_return;
        std::atomic<int>& mine = core == 0 ? first : core == 2 ? second : third;
        net.tcp_ip().join_group(to);
        auto socket = net.tcp_ip().udp_bind(5000); // this core's own, which no other knows
        std::array<std::byte, 16> room;
        while (true) {
          const auto got = co_await socket.receive_from(lease::borrow(room), net.core().stop());
          if (!got.status)
            co_return;
          ++mine;
        }
      },
      std::as_const(group), heard[0], heard[1], heard[2]);
  CHECK_EQ(heard[0].load(), guests);
  CHECK_EQ(heard[1].load(), guests);
  CHECK_EQ(heard[2].load(), guests);
  for (std::size_t core = 1; core < 4; ++core) // the frames did come on every channel
    CHECK(at.board.card().frames_of(core) > 2);
  // Three quarters or so, and the others on the first.
  const std::uint64_t further = at.board.card().groups_on_lanes();
  CHECK(further > static_cast<std::uint64_t>(guests) / 2);
  CHECK(further < static_cast<std::uint64_t>(guests));
  at.board.tell_shares();
  CHECK(at.board.told().back().ends_with("further channels: " + std::to_string(further)));
}

TEST_CASE("board lanes: an adapter that goes while the cores join, or while some are done") {
  // The start takes some milliseconds, so the first steps go through it.
  for (int step = 0; step < 24; ++step) {
    pc at(4, 4, static_cast<std::uint64_t>(step) + 1);
    shop it;
    std::string who;
    at.board.after(time::microseconds(step * step * 20), [&at] { at.board.take_adapter(); });
    at.board.after(2_s, [&at] {
      at.board.add_adapter();
      at.board.adapter().most_further = 3;
    });
    at.office.loop.spawn([](pc& there, shop& to, std::string& out) -> task<void> {
      (void)co_await there.office.loop.sleep_for(20_s);
      out = co_await who_answers(there.guest, address_of(to), 40);
      to.closes = true;
    }(at, it, who));
    open(at, it);
    CHECK_EQ(cores_of(who), all_of(4));
  }
  pc at(4);
  shop it;
  std::string who;
  at.office.loop.spawn([](pc& there, shop& to, std::string& out) -> task<void> {
    (void)co_await there.office.loop.sleep_for(12_s);
    there.board.take_adapter();
    (void)co_await there.office.loop.sleep_for(2_s);
    there.board.add_adapter();
    there.board.adapter().most_further = 3;
    (void)co_await there.office.loop.sleep_for(20_s);
    out = co_await who_answers(there.guest, address_of(to), 40);
    to.closes = true;
  }(at, it, who));
  net::run_on_every_core(
      at.board, {.hostname = "pc"},
      [](auto& net, shared_address& own, std::atomic<int>& ended,
         std::atomic<bool>& closes) -> task<void> {
        if (net.core().index() >= 2) {
          (void)co_await net.loop().sleep_for(8_s); // done before the adapter goes
          co_return;
        }
        co_await run_shop(net, own, ended, closes);
      },
      it.own, it.ended, it.closes);
  CHECK_EQ(cores_of(who), std::string("01"));
}

TEST_CASE("board lanes: an adapter starts as fast as the host answers") {
  pc at(4, 4);
  std::vector<bool> there; // each millisecond
  for (int ms = 1; ms <= 100; ++ms)
    at.board.after(time::milliseconds(ms),
                   [&at, &there] { there.push_back(at.board.card().link_up()); });
  std::atomic<int> ran = 0;
  net::run_on_every_core(
      at.board, {.hostname = "pc"},
      [](auto& net, std::atomic<int>& all) -> task<void> {
        (void)co_await net.loop().sleep_for(200_ms);
        ++all;
      },
      ran);
  CHECK_EQ(there.size(), 100u);
  CHECK_EQ(std::ranges::count(there, false), 0);
}

TEST_CASE("board lanes: programs that end while the adapter starts end the call") {
  for (int step = 0; step < 24; ++step) {
    pc at(4, 4, static_cast<std::uint64_t>(step) + 1);
    std::atomic<int> ran = 0;
    const int wait = step * step * 20;
    for (int again = 0; again < 2; ++again)
      net::run_on_every_core(
          at.board, {.hostname = "pc"},
          [](auto& net, const int& us, std::atomic<int>& all) -> task<void> {
            (void)co_await net.loop().sleep_for(time::microseconds(us));
            ++all;
          },
          std::as_const(wait), ran);
    CHECK_EQ(ran.load(), 8);
    CHECK(at.office.network.w.now() < time::instant{} + 20_s);
  }
}

TEST_CASE("board lanes: a core that computes while the adapter is replaced is named") {
  for (const bool replaced : {true, false}) {
    pc at(4);
    shop it;
    std::string who;
    at.office.loop.spawn([](pc& there, shop& to, bool goes, std::string& out) -> task<void> {
      (void)co_await there.office.loop.sleep_for(15_s);
      if (goes) {
        there.board.take_adapter();
        (void)co_await there.office.loop.sleep_for(2_s);
        there.board.add_adapter();
        there.board.adapter().most_further = 3;
      }
      (void)co_await there.office.loop.sleep_for(80_s);
      out = co_await who_answers(there.guest, address_of(to), 40);
      to.closes = true;
    }(at, it, replaced, who));
    net::run_on_every_core(
        at.board, {.hostname = "pc"},
        [](auto& net, pc& all, shared_address& own, std::atomic<int>& ended,
           std::atomic<bool>& closes) -> task<void> {
          if (net.core().index() == 2) {
            (void)co_await net.loop().sleep_for(10_s);
            all.board.compute(2, 60_s);
          }
          co_await run_shop(net, own, ended, closes);
        },
        at, it.own, it.ended, it.closes);
    CHECK_EQ(cores_of(who), all_of(4));
    const auto named = std::ranges::count_if(at.board.told(), [](const std::string& line) {
      return line == "no network: the network adapter has waited 5 s for core 2, whose program "
                     "does not let its loop turn";
    });
    CHECK_EQ(named, replaced ? 1 : 0);
  }
}

TEST_CASE("board lanes: a host that falls silent before the end does not keep the machine") {
  for (const bool another : {false, true}) {
    pc at(4);
    shop it;
    at.board.after(12_s, [&at] {
      at.board.adapter().mute_rndis = {8}; // the keepalive
      at.board.host.mute = {hv::channel_message_type::unload, hv::channel_message_type::close,
                            hv::channel_message_type::gpadl_teardown};
    });
    at.board.after(13_s, [&it] { it.closes = true; });
    open(at, it);
    CHECK_EQ(it.ended.load(), 4);
    CHECK(at.board.vm().running()); // nobody needs the memory at once
    CHECK(at.office.network.w.now() < time::instant{} + 60_s);
    at.board.adapter().mute_rndis.clear();
    at.board.host.mute.clear();
    if (!another)
      continue; // the board leaves the bus with what is left
    shop next;
    std::string who;
    at.office.loop.spawn([](pc& there, shop& to, std::string& out) -> task<void> {
      (void)co_await there.office.loop.sleep_for(30_s);
      out = co_await who_answers(there.guest, address_of(to), 40);
      to.closes = true;
    }(at, next, who));
    open(at, next);
    CHECK_EQ(cores_of(who), all_of(4));
  }
}

TEST_CASE("board lanes: one program after another, each with other cores") {
  pc at(4);
  for (const std::size_t cores : {4u, 2u, 1u, 3u}) {
    std::atomic<int> ran = 0;
    net::run_on_every_core(
        net::at_most{cores}, at.board, {.hostname = "pc"},
        [](auto& net, std::atomic<int>& all) -> task<void> {
          (void)co_await net.loop().sleep_for(10_s);
          CHECK(net.own_address().has_value());
          ++all;
        },
        ran);
    CHECK_EQ(ran.load(), static_cast<int>(cores));
    CHECK_EQ(at.board.card().driver().further_channels(), cores - 1);
  }
  CHECK_EQ(at.board.card().adapters(), std::uint64_t{4});
  net::machine alone(at.board, {.hostname = "pc"}); // and one without other cores
  bool had = false;
  net::run(alone, [&had](auto& net) {
    return [](auto& on, bool& has) -> task<void> {
      (void)co_await on.loop().sleep_for(10_s);
      has = on.own_address().has_value();
    }(net, had);
  });
  CHECK(had);
  CHECK_EQ(at.board.card().adapters(), std::uint64_t{5});
}

TEST_CASE("board lanes: the board says which core has which channel, and each core's frames") {
  pc at(4, 2);
  shop it;
  at.board.after(12_s, [&] { at.board.power.ask(); });
  open(at, it);
  at.board.tell_shares();
  const std::vector<std::string>& told = at.board.told();
  REQUIRE(told.size() >= 2);
  CHECK_EQ(told[0], std::string("network adapter: 2 channels for 4 cores; core:channel 0:0 1:1 "
                                "2:0 3:1"));
  CHECK(told.back().starts_with("network adapter: frames of each core: 0:"));
  CHECK(told.back().contains("% of the mean; group datagrams on further channels: "));
}

TEST_CASE("board lanes: a machine leaves the bus for the frames that a host keeps at the end") {
  pc at(3);
  shop it;
  std::string who;
  char last = '-'; // who answered while the host kept what was sent
  at.office.loop.spawn([](pc& there, shop& to, std::string& out, char& kept) -> task<void> {
    (void)co_await there.office.loop.sleep_for(10_s);
    out = co_await who_answers(there.guest, address_of(to), 12);
    there.board.adapter().hold_sends = true;
    // The host closes each channel, and never says that it is done with these two's memory.
    for (const std::uint32_t lane : {1u, 2u})
      there.board.adapter().further(lane).mute = {hv::channel_message_type::gpadl_teardown};
    there.board.after(1_s, [&to] { to.closes = true; });
    // By a core whose channel is one of them. The first core's frames wait for the next network.
    for (std::uint8_t i = 0; i < 20 && (kept == '-' || kept == '0'); ++i)
      kept = co_await visit(there.guest, address_of(to), i);
  }(at, it, who, last));
  open(at, it);
  CHECK_EQ(cores_of(std::exchange(who, {})), all_of(3));
  CHECK(last == '1' || last == '2');
  CHECK_EQ(it.ended.load(), 3);
  CHECK(!at.board.vm().running());
  // The next program has a machine that joins again.
  at.board.adapter().hold_sends = false;
  for (const std::uint32_t lane : {1u, 2u})
    at.board.adapter().further(lane).mute.clear();
  shop next;
  at.office.loop.spawn([](pc& there, shop& to, std::string& out) -> task<void> {
    (void)co_await there.office.loop.sleep_for(10_s);
    out = co_await who_answers(there.guest, address_of(to), 30);
    to.closes = true;
  }(at, next, who));
  open(at, next);
  CHECK_EQ(cores_of(who), all_of(3));
}

TEST_CASE("board lanes: what one core's program throws ends all of them, and is thrown") {
  for (const std::size_t culprit : {0u, 2u}) {
    pc at(4);
    std::string said;
    try {
      net::run_on_every_core(
          at.board, {.hostname = "pc"},
          [](auto& net, const std::size_t& who) -> task<void> {
            (void)co_await net.loop().sleep_for(6_s);
            if (net.core().index() == who)
              raise<state_conflict>(errc::closed);
            (void)co_await net.loop().sleep_for(3600_s, net.core().stop());
          },
          std::as_const(culprit));
    } catch (const failure& why) {
      said = why.what();
    }
    CHECK(!said.empty());
    CHECK(at.office.network.w.now() < time::instant{} + 30_s);
  }
}

namespace {

// Three short writes in one turn, a second after the guest came, and then nothing for a second.
// `wrote` says when.
task<void> writes_thrice(auto guest, exec::executor& loop, char digit,
                         std::atomic<std::int64_t>& wrote) {
  std::vector<std::byte> room(100, std::byte(digit));
  (void)co_await loop.sleep_for(1_s);
  wrote = loop.now().ns;
  for (int i = 0; i < 3; ++i) {
    auto some = lease::borrow(room);
    some.commit(100);
    (void)co_await guest.write(std::move(some), {}, io::write);
  }
  (void)co_await loop.sleep_for(1_s);
}
// The simulated host does its work when core 0 looks, so that one wakes each millisecond: what
// another core sent and told the host of is on the cable as soon.
task<void> looks_often(exec::executor& loop, io::cancel_token stop) {
  while (true) {
    const auto slept = co_await loop.sleep_for(1_ms, stop);
    if (!slept)
      co_return;
  }
}
struct tail_heard {
  char who = '-';             // the core that wrote it
  std::size_t bytes = 0;      // in the first read
  std::uint64_t segments = 0; // that brought them
  time::duration late;        // from the writes to the read's end
};
task<void> hears_tails(pc& at, shared_address& own, std::atomic<std::int64_t>& wrote,
                       std::vector<tail_heard>& heard) {
  (void)co_await at.office.loop.sleep_for(12_s);
  const auto to = own.with([](const auto& now) { return now.value_or(io::ipv4_address{}); });
  for (int i = 0; i < 40; ++i) {
    auto line = co_await at.guest.tcp6_connect(io::ipv6_endpoint(io::ipv4_endpoint(to, door_port)));
    REQUIRE(line.has_value());
    (void)co_await at.office.loop.sleep_for(500_ms);
    const std::uint64_t before = at.guest.stats().tcp_segments_in;
    std::vector<std::byte> room(2000);
    const auto got = co_await line->read(lease::borrow(room));
    REQUIRE(got.status.value_or(0) != 0);
    heard.push_back({std::to_integer<char>(room[0]), *got.status,
                     at.guest.stats().tcp_segments_in - before,
                     at.office.loop.now() - time::instant{wrote.load()}});
    // To its end and past it, so that nothing of this line counts for the next one.
    CHECK_EQ((co_await line->read(lease::borrow(room))).status.value_or(1), 0u);
    line->close();
    (void)co_await at.office.loop.sleep_for(500_ms);
  }
  at.board.power.ask();
}

} // namespace

TEST_CASE("board lanes: short writes of one turn leave as it ends in one frame, and the host is "
          "told, on every core's channel") {
  pc at(4);
  shared_address own;
  std::atomic<std::int64_t> wrote = 0;
  std::vector<tail_heard> heard;
  at.office.loop.spawn(hears_tails(at, own, wrote, heard));
  net::run_on_every_core(
      at.board, {.hostname = "pc"},
      [](auto& net, shared_address& mine, std::atomic<std::int64_t>& when) -> task<void> {
        (void)co_await net.loop().sleep_for(10_s);
        if (net.core().index() == 0) {
          mine.with([&](auto& to) {
            const auto now = net.own_address();
            to = now ? std::optional(now->v4()) : std::nullopt;
          });
          net.loop().spawn(looks_often(net.loop(), net.core().stop()));
        }
        auto door = net.listen({io::ipv6_address::any(), door_port});
        while (auto guest = co_await door.accept(net.core().stop()))
          net.loop().spawn(writes_thrice(std::move(*guest), net.loop(),
                                         static_cast<char>('0' + net.core().index()), when));
      },
      own, wrote);
  std::string who;
  for (const tail_heard& one : heard) {
    who += one.who;
    CHECK_EQ(one.bytes, 300u);
    CHECK_EQ(one.segments, 1u);
    CHECK(one.late < 5_ms); // no timer of a core that would send it comes so soon
  }
  CHECK_EQ(cores_of(who), all_of(4));
}

TEST_CASE(
    "board lanes: a socket says when its core's own channel is full, and sends nothing then") {
  pc at(4);
  std::atomic<int> filled = 0;
  net::run_on_every_core(
      at.board, {.hostname = "pc"},
      [](auto& net, pc& there, std::atomic<int>& right) -> task<void> {
        (void)co_await net.loop().sleep_for(10_s);
        if (net.core().index() == 0) {
          (void)co_await net.loop().sleep_for(30_s);
          net.core().end_all();
          co_return;
        }
        const auto core = static_cast<std::uint32_t>(net.core().index());
        (void)co_await net.loop().sleep_for(5_s * core); // one after the other
        const io::ipv6_endpoint guest(io::ipv4_endpoint(net::testing::addr(20), 9000));
        auto socket = net.bind({{}, static_cast<std::uint16_t>(5000 + core)});
        std::array<std::byte, 100> bytes{};
        const auto send = [&] {
          lease one = lease::borrow(bytes);
          one.commit(bytes.size());
          return socket.send_to(std::move(one), guest);
        };
        (void)co_await send(); // it learns where that is
        (void)co_await net.loop().sleep_for(1_s);
        there.board.adapter().hold_sends = true;
        there.board.adapter().channel(core)->paused = true;
        std::size_t sent = 0;
        bool all_taken = true;
        for (; sent < 20'000 && socket.room_to_send(); ++sent) {
          const auto said = co_await send();
          all_taken = all_taken && said.status.has_value();
        }
        std::size_t more = 0; // it says no fewer than it has to
        for (bool taken = true; taken && more < 20'000; more += taken ? 1 : 0) {
          const auto said = co_await send();
          taken = said.status.has_value();
        }
        const bool good = all_taken && sent > 500 && sent < 20'000 && more < sent;
        there.board.host.resume(*there.board.adapter().channel(core));
        there.board.adapter().release_sends();
        there.board.adapter().hold_sends = false;
        (void)co_await net.loop().sleep_for(1_s);
        const bool room = socket.room_to_send();
        const auto last = co_await send();
        right += good && room && last.status.has_value() ? 1 : 0;
      },
      at, filled);
  CHECK_EQ(filled.load(), 3);
}

TEST_CASE("board lanes: with fewer channels than cores each core still answers") {
  for (const std::uint32_t channels : {1u, 2u, 3u}) {
    pc at(4, channels);
    shop it;
    std::string who;
    at.office.loop.spawn([](pc& there, shop& to, std::string& out) -> task<void> {
      (void)co_await there.office.loop.sleep_for(10_s);
      out = co_await who_answers(there.guest, address_of(to), 40);
      there.board.power.ask();
    }(at, it, who));
    open(at, it);
    CHECK_EQ(cores_of(who), all_of(4));
    CHECK_EQ(it.ended.load(), 4);
  }
}
