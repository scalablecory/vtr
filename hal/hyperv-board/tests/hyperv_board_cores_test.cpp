// A program on every processor of a machine on the simulated Hyper-V host
// (net::run_on_every_core): one adapter and one address for all of them, an adapter that is taken
// away and another that comes, and the host's wish to switch off.
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <utility>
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

using board_type = net::testing::with_cores<hv::testing::board>;
static_assert(net::many_core_board<board_type>);

struct pc {
  net::testing::office office;
  board_type board{net::testing::cores_there{.count = 4}, office};
  net::stack& guest = office.add_machine(20);
  pc() { guest.configure({net::testing::addr(20), 24, {}}); }
};

constexpr std::uint16_t door_port = 80;

lease one_byte(std::span<std::byte, 1> room) {
  lease made = lease::borrow(room);
  made.commit(1);
  return made;
}

// Tells each guest which processor it is.
task<void> tell_core(auto guest, char digit) {
  std::array<std::byte, 1> room{std::byte(digit)};
  try {
    (void)co_await guest.write(one_byte(room), {}, io::write_option::flush);
    guest.shutdown_write();
  } catch (const failure&) { // the guest is gone
  }
}
task<void> serve(auto& net) {
  auto door = net.listen({io::ipv6_address::any(), door_port});
  while (auto guest = co_await door.accept(net.core().stop()))
    net.loop().spawn(tell_core(std::move(*guest), static_cast<char>('0' + net.core().index())));
}

// Who answers `times` guests at that address: '-' for nobody.
task<std::string> who_answers(net::stack& from, io::ipv4_address at, int times) {
  std::string who;
  for (int i = 0; i < times; ++i) {
    char one = '-';
    try {
      if (auto line =
              co_await from.tcp6_connect(io::ipv6_endpoint(io::ipv4_endpoint(at, door_port)))) {
        std::array<std::byte, 1> room{};
        const auto got = co_await line->read(lease::borrow(room));
        if (got.status && *got.status == 1)
          one = std::to_integer<char>(room[0]);
      }
    } catch (const failure&) { // refused, or cut off
    }
    who += one;
  }
  co_return who;
}
bool all_four_and_nobody_else(const std::string& who) {
  return who.find_first_not_of("0123") == std::string::npos && who.find('0') != std::string::npos &&
         who.find('1') != std::string::npos && who.find('2') != std::string::npos &&
         who.find('3') != std::string::npos;
}

using shared_address = sync::guarded<std::optional<io::ipv4_address>>;

} // namespace

TEST_CASE("board cores: each processor's network keeps the contract of a network") {
  pc at;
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

TEST_CASE("board cores: each processor has guests at one address, also with the next adapter") {
  pc at;
  shared_address own;
  std::string before, after;
  struct {
    shared_address& own;
    std::string &before, &after;
  } with{own, before, after};
  at.office.loop.spawn([](pc& it, auto& to) -> task<void> {
    const auto there = [&to] {
      return to.own.with([](const auto& now) { return now.value_or(io::ipv4_address{}); });
    };
    (void)co_await it.office.loop.sleep_for(10_s);
    to.before = co_await who_answers(it.guest, there(), 40);
    it.board.take_adapter();
    (void)co_await it.office.loop.sleep_for(2_s);
    it.board.add_adapter();
    (void)co_await it.office.loop.sleep_for(20_s);
    to.after = co_await who_answers(it.guest, there(), 40);
    it.board.power.ask();
  }(at, with));
  std::atomic<int> ended = 0;
  net::run_on_every_core(
      at.board, {.hostname = "pc"},
      [](auto& net, shared_address& mine, std::atomic<int>& over) -> task<void> {
        if (net.core().index() == 3)
          net.loop().spawn([](auto& on, shared_address& tell) -> task<void> {
            while (!on.core().stop().requested()) {
              const auto now = on.own_address();
              tell.with([&](auto& it) { it = now ? std::optional(now->v4()) : std::nullopt; });
              (void)co_await on.loop().sleep_for(500_ms, on.core().stop());
            }
          }(net, mine));
        co_await serve(net);
        ++over;
      },
      own, ended);
  CHECK(all_four_and_nobody_else(before));
  CHECK(all_four_and_nobody_else(after));
  CHECK_EQ(at.board.card().adapters(), std::uint64_t{2});
  CHECK_EQ(ended.load(), 4);
  CHECK(!at.board.wants_restart());
}

TEST_CASE("board cores: all processors end with the machine's switch, whatever they wait for") {
  pc at;
  at.board.after(12_s, [&] { at.board.power.ask(); });
  std::atomic<int> ended = 0;
  net::run_on_every_core(
      at.board, {.hostname = "pc"},
      [](auto& net, std::atomic<int>& over) -> task<void> {
        if (net.core().index() == 2) { // a connection that nobody answers
          try {
            (void)co_await net.connect(
                {io::ipv6_address::mapped(net::testing::addr(99)), door_port}, net.core().stop());
          } catch (const failure&) {
          }
        }
        (void)co_await net.loop().sleep_for(3600_s, net.core().stop());
        ++over;
      },
      ended);
  CHECK_EQ(ended.load(), 4);
  CHECK(at.office.network.w.now() < time::instant{} + 60_s);
}
