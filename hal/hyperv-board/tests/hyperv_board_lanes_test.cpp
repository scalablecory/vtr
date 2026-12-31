// A program on every processor of a machine on the simulated Hyper-V host, each with a channel of
// the network adapter for its own connections (hv::lanes_board, decision 0292): with as many
// channels as cores and with fewer, an adapter that is replaced, one program after another, and
// what a host does that takes its time or never answers.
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

constexpr std::uint16_t door_port = 80;
constexpr std::size_t text_bytes = 4000; // several frames each way

// Says which core it is, then everything back that the guest says.
task<void> echo(auto guest, char digit) {
  std::vector<std::byte> room(2000);
  room[0] = std::byte(digit);
  try {
    auto first = lease::borrow(room);
    first.commit(1);
    (void)co_await guest.write(std::move(first), {}, io::flush);
    while (true) {
      const auto got = co_await guest.read(lease::borrow(room));
      if (!got.status || *got.status == 0)
        break;
      auto back = lease::borrow(room);
      back.commit(static_cast<std::uint32_t>(*got.status));
      (void)co_await guest.write(std::move(back), {}, io::flush);
    }
    guest.shutdown_write();
  } catch (const failure&) { // the guest is gone
  }
}
task<void> serve(auto& net) {
  auto door = net.listen({io::ipv6_address::any(), door_port});
  while (auto guest = co_await door.accept(net.core().stop()))
    net.loop().spawn(echo(std::move(*guest), static_cast<char>('0' + net.core().index())));
}

// One visit: the core that answered, or '-' when what came back is not what was said, whole and in
// order.
task<char> visit(net::stack& from, io::ipv4_address at, std::uint8_t mark) {
  std::vector<std::byte> said(text_bytes);
  for (std::size_t i = 0; i < said.size(); ++i)
    said[i] = static_cast<std::byte>(i * 7 + mark);
  try {
    auto line = co_await from.tcp6_connect(io::ipv6_endpoint(io::ipv4_endpoint(at, door_port)));
    if (!line)
      co_return '-';
    std::vector<std::byte> room(2000), heard;
    auto out = lease::borrow(said);
    out.commit(static_cast<std::uint32_t>(said.size()));
    (void)co_await line->write(std::move(out), {}, io::flush);
    line->shutdown_write();
    while (true) {
      const auto got = co_await line->read(lease::borrow(room));
      if (!got.status || *got.status == 0)
        break;
      heard.insert(heard.end(), room.begin(),
                   room.begin() + static_cast<std::ptrdiff_t>(*got.status));
    }
    if (heard.size() != said.size() + 1 || !std::equal(said.begin(), said.end(), heard.begin() + 1))
      co_return '-';
    co_return std::to_integer<char>(heard[0]);
  } catch (const failure&) { // refused, or cut off
    co_return '-';
  }
}
task<std::string> who_answers(net::stack& from, io::ipv4_address at, int times) {
  std::string who;
  for (int i = 0; i < times; ++i) {
    const char one = co_await visit(from, at, static_cast<std::uint8_t>(i));
    who += one;
  }
  co_return who;
}
// Each of so many cores, and never nobody.
std::string cores_of(const std::string& who) {
  const std::set<char> each(who.begin(), who.end());
  return {each.begin(), each.end()};
}
std::string all_of(std::size_t cores) { return std::string("01234567").substr(0, cores); }

using shared_address = sync::guarded<std::optional<io::ipv4_address>>;

// Serves until the machine's switch, which is for good, or `closes`. Core 0 says at which address.
struct shop {
  shared_address own;
  std::atomic<int> ended = 0;
  std::atomic<bool> closes = false;
};
task<void> run_shop(auto& net, shared_address& own, std::atomic<int>& ended,
                    std::atomic<bool>& closes) {
  if (net.core().index() == 0)
    net.loop().spawn([](auto& on, shared_address& to, std::atomic<bool>& end) -> task<void> {
      while (!on.core().stop().requested()) {
        const auto now = on.own_address();
        to.with([&](auto& mine) { mine = now ? std::optional(now->v4()) : std::nullopt; });
        if (end)
          on.core().end_all();
        (void)co_await on.loop().sleep_for(500_ms, on.core().stop());
      }
    }(net, own, closes));
  co_await serve(net);
  ++ended;
}
io::ipv4_address address_of(shop& it) {
  return it.own.with([](const auto& now) { return now.value_or(io::ipv4_address{}); });
}
void open(pc& at, shop& it) {
  net::run_on_every_core(
      at.board, {.hostname = "pc"},
      [](auto& net, shared_address& own, std::atomic<int>& ended, std::atomic<bool>& closes) {
        return run_shop(net, own, ended, closes);
      },
      it.own, it.ended, it.closes);
}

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
  net::run(alone, [&](auto& net) -> task<void> {
    (void)co_await net.loop().sleep_for(10_s);
    had = net.own_address().has_value();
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
  CHECK(told.back().ends_with("% of the mean"));
}

TEST_CASE("board lanes: a machine leaves the bus for the frames that a host keeps at the end") {
  pc at(3);
  shop it;
  std::string who;
  at.office.loop.spawn([](pc& there, shop& to, std::string& out) -> task<void> {
    (void)co_await there.office.loop.sleep_for(10_s);
    out = co_await who_answers(there.guest, address_of(to), 12);
    there.board.adapter().hold_sends = true;
    // The host closes each channel, and never says that it is done with these two's memory.
    for (const std::uint32_t lane : {1u, 2u})
      there.board.adapter().further(lane).mute = {hv::channel_message_type::gpadl_teardown};
    there.board.after(1_s, [&to] { to.closes = true; });
    (void)co_await visit(there.guest, address_of(to), 1);
  }(at, it, who));
  open(at, it);
  CHECK_EQ(cores_of(std::exchange(who, {})), all_of(3));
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
