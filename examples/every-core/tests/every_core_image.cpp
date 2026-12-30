// net::run_on_every_core in an image (ctest every_core_qemu): each core of a PC with one network
// card of one queue runs the contract of net::network, all at the same time, and answers then at
// one port with its number. A visitor's 'q' ends the program, which comes back and says how it was.
#include "pc_board.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <utility>
#include <vtr/exec/event_loop.hpp>
#include <vtr/net/testing/network_contract.hpp>
#include <vtr/net_config/every_core.hpp>
#include <vtr/platform/multicore_board.hpp>

using namespace vtr;

namespace {

using board_type = platform::multicore<pc_board<e1000::e1000e_chip, platform::mmio_again>>;
static_assert(net::many_core_board<board_type>);

// Runs the contract when a core begins, before its program.
struct contract {
  explicit contract(auto& net) {
    struct fixture {
      decltype(net) on;
      auto& network() noexcept { return on; }
      io::ipv6_address own_address() noexcept { return *on.own_address(); }
      std::uint16_t closed_port() noexcept { return 7; }
      bool run(task<void> work) {
        work.handle().resume();
        const time::instant until = on.loop().now() + time::seconds(20);
        exec::event_loop(on.loop(), [&] { return work.done() || on.loop().now() > until; }, on);
        return work.done();
      }
    } fixed{net};
    if (!fixed.run([](auto& on) -> task<void> {
          while (on.ipv4().now().address.is_any() || on.ipv6().now().address.is_any())
            (void)co_await on.loop().sleep_for(time::milliseconds(100));
        }(net))) {
      platform::print("every core: core %zu has no address\n", net.core().index());
      return;
    }
    for (const char* name : net::testing::network_case_names) {
      const auto report = net::testing::run_network_case(fixed, name);
      if (!report.ok())
        platform::print("every core: core %zu: %s: line %d: %s\n", net.core().index(), name,
                        report.line, report.expr);
      held += report.ok() ? 1 : 0;
    }
  }
  int held = 0;
};

task<void> tell_core(auto guest, auto core) {
  std::array<std::byte, 8> room;
  try {
    const auto asked = co_await guest.read(lease::borrow(room));
    if (!asked.status || *asked.status == 0)
      co_return;
    if (room[0] == std::byte{'q'})
      core.end_all();
    room[0] = std::byte(static_cast<char>('0' + core.index()));
    lease answer = lease::borrow(room);
    answer.commit(1);
    (void)co_await guest.write(std::move(answer), {}, io::write_option::flush);
    guest.shutdown_write();
  } catch (const failure&) { // the guest is gone
  }
}

task<void> serve(auto& net, const contract& kept, std::atomic<int>& guests) {
  auto door = net.listen({io::ipv6_address::any(), 80});
  platform::print("every core: core %zu of %zu: %d cases hold\n", net.core().index(),
                  net.core().count(), kept.held);
  while (auto guest = co_await door.accept(net.core().stop())) {
    ++guests;
    net.loop().spawn(tell_core(std::move(*guest), net.core()));
  }
}

} // namespace

int platform::app_main() noexcept try {
  static board_type board;
  std::atomic<int> guests = 0;
  net::run_on_every_core(
      board, {.hostname = "every-core"},
      [](auto& net, const contract& kept, std::atomic<int>& all) { return serve(net, kept, all); },
      net::one_each<contract>(), guests);
  print("every core: %d guests, and all have ended\n", guests.load());
  // The cores sleep, and take a second program.
  std::atomic<unsigned> again = 0;
  net::run_on_every_core(
      board, {.hostname = "every-core"},
      [](auto&, std::atomic<unsigned>& all) -> task<void> {
        ++all;
        co_return;
      },
      again);
  print("every core: a second program ran on %u\n", again.load());
  return 0;
} catch (const failure& failed) {
  print("every core: %s\n", failed.what());
  return 1;
}
