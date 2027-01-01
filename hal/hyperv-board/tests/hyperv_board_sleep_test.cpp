// When the host interrupts the processors of a board for the network's packets: while they sleep,
// and not while they are awake (vmbus_interrupts::asks_before_sleep). And that nothing waits for
// an interrupt that a processor which computes does not get.
#include "lanes_shop.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/hyperv/testing/netvsp_model.hpp>
#include <vtr/hyperv/testing/vmbus_host.hpp>
#include <vtr/hyperv_board/testing/board.hpp>
#include <vtr/net_config/every_core.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/with_cores.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
namespace hv = vtr::hyperv;

namespace {

// The DHCP client asks whether somebody has the address before it takes it (RFC 5227).
constexpr time::duration has_address_after = 10_s;
constexpr std::size_t the_core = 2; // with a channel of its own, which has its number

struct pc {
  using shared_by_threads = void; // the cores of this board take turns, in one thread
  net::testing::office office;
  net::testing::with_cores<hv::testing::lanes_board> board{
      net::testing::cores_there{.count = 3, .seed = 1}, office};
  net::stack& guest = office.add_machine(20);
  pc() { guest.configure({net::testing::addr(20), 24, {}}); }
  hv::testing::host_channel& channel() { return *board.adapter().channel(the_core); }
};
io::ipv6_endpoint door() {
  return io::ipv6_endpoint(io::ipv4_endpoint(net::testing::addr(20), lanes::door_port));
}

constexpr int lines_sent = 60;
// The guest of one connection: a short line each millisecond, from 200 ms on.
task<void> talks(pc& at) {
  auto listener = at.guest.tcp6_listen(lanes::door_port);
  auto line = co_await listener.accept();
  REQUIRE(line.has_value());
  (void)co_await at.office.loop.sleep_for(200_ms);
  std::vector<std::byte> room(100);
  for (int i = 0; i < lines_sent; ++i) {
    auto out = lease::borrow(room);
    out.commit(100);
    (void)co_await line->write(std::move(out), {}, io::flush);
    (void)co_await at.office.loop.sleep_for(1_ms);
  }
  (void)co_await at.office.loop.sleep_for(5_s);
}

struct counts {
  using shared_by_threads = void; // as pc
  std::uint64_t interrupts = 0, frames = 0;
};
// What comes to that core within 300 ms, in which it is awake or sleeps half a millisecond at a
// time.
counts while_it(const bool awake) {
  pc at;
  at.office.loop.spawn(talks(at));
  counts seen;
  net::run_on_every_core(
      at.board, {.hostname = "pc"},
      [](auto& net, pc& all, bool stays_awake, counts& out) -> task<void> {
        if (net.core().index() != the_core) {
          (void)co_await net.loop().sleep_until(time::instant::max(), net.core().stop());
          co_return;
        }
        (void)co_await net.loop().sleep_for(has_address_after);
        auto line = co_await net.connect(door());
        CHECK(line.has_value());
        (void)co_await net.loop().sleep_for(150_ms);
        const std::uint64_t interrupts = all.channel().interrupts;
        const std::uint64_t frames = all.board.card().frames_of(the_core);
        const time::instant end = net.loop().now() + 300_ms;
        while (net.loop().now() < end) {
          if (stays_awake) {
            all.board.compute(the_core, 500_us);
            co_await net.loop().yield();
          } else {
            (void)co_await net.loop().sleep_for(500_us);
          }
        }
        out = {all.channel().interrupts - interrupts,
               all.board.card().frames_of(the_core) - frames};
        net.core().end_all();
      },
      at, awake, seen);
  return seen;
}

} // namespace

TEST_CASE("board sleep: a further processor is interrupted for its frames only while it sleeps") {
  const counts awake = while_it(true), asleep = while_it(false);
  CHECK(awake.frames >= lines_sent);
  CHECK(awake.interrupts <= 1); // it may have been asleep before the first
  CHECK(asleep.frames >= lines_sent);
  CHECK(asleep.interrupts >= lines_sent / 2);
}

namespace {
struct ending {
  using shared_by_threads = void; // as pc
  std::uint64_t interrupts = 0;
  std::size_t held_before = 0, held_after = 0;
  time::instant at{};
  time::duration took{}; // from there until all cores have returned
};
// That core sends a frame and computes for 50 ms, and all end. `late`: the host says that the frame
// is sent in the middle of those, and else at once.
ending end_after(const bool late) {
  pc at;
  at.office.loop.spawn([](pc& all) -> task<void> {
    auto listener = all.guest.tcp6_listen(lanes::door_port);
    auto line = co_await listener.accept();
    (void)co_await all.office.loop.sleep_for(60_s);
  }(at));
  ending seen;
  net::run_on_every_core(
      at.board, {.hostname = "pc"},
      [](auto& net, pc& all, bool says_late, ending& out) -> task<void> {
        if (net.core().index() != the_core) {
          (void)co_await net.loop().sleep_until(time::instant::max(), net.core().stop());
          co_return;
        }
        (void)co_await net.loop().sleep_for(has_address_after);
        auto line = co_await net.connect(door());
        REQUIRE(line.has_value());
        hv::testing::netvsp& card = all.board.adapter();
        card.hold_sends = says_late;
        std::vector<std::byte> room(100);
        auto words = lease::borrow(room);
        words.commit(100);
        (void)co_await line->write(std::move(words), {}, io::flush);
        out.held_before = card.sends_held();
        all.board.after(5_ms, [&card] {
          card.hold_sends = false;
          card.release_sends();
        });
        out.interrupts = all.channel().interrupts;
        all.board.compute(the_core, 50_ms);
        out.interrupts = all.channel().interrupts - out.interrupts;
        out.held_after = card.sends_held();
        out.at = net.loop().now();
        net.core().end_all();
      },
      at, late, seen);
  seen.took = at.office.network.w.now() - seen.at;
  return seen;
}
} // namespace

TEST_CASE("board sleep: the end finds what the host finished in silence while a core computed") {
  const ending seen = end_after(true), at_once = end_after(false);
  CHECK(seen.held_before != 0);
  CHECK_EQ(seen.held_after, 0u);
  CHECK_EQ(seen.interrupts, 0u);
  // Nobody waited for a word that had come, as for a host that is silent.
  CHECK(seen.took < at_once.took + 100_ms);
}

namespace {
// The program of the first processor, which counts its interrupts awake, asleep and between.
task<void> counts_interrupts(hv::testing::board& board, auto& on) {
  (void)co_await on.loop().sleep_for(has_address_after);
  const hv::testing::frame_bytes frame(60); // of no protocol
  hv::testing::host_channel& channel = *board.adapter().channel();
  board.adapter().arrive(frame);
  co_await on.loop().yield();
  co_await on.loop().yield();
  // Awake: its loop turns between two of them.
  const std::uint64_t before = channel.interrupts;
  const std::uint64_t received = board.card().driver().stats().received;
  for (int i = 0; i < 20; ++i) {
    board.adapter().arrive(frame);
    co_await on.loop().yield();
    co_await on.loop().yield();
  }
  CHECK_EQ(board.card().driver().stats().received - received, 20u);
  CHECK_EQ(channel.interrupts - before, 0u);
  // Asleep.
  for (int i = 0; i < 20; ++i) {
    board.after(500_us, [&] { board.adapter().arrive(frame); });
    (void)co_await on.loop().sleep_for(1_ms);
  }
  CHECK_EQ(channel.interrupts - before, 20u);
  // As it falls asleep: the machine's own wait turns back, once. The frame before is read while
  // the core is awake, which ends the interrupts that the last sleep asked for.
  board.adapter().arrive(frame);
  co_await on.loop().yield();
  co_await on.loop().yield();
  board.adapter().arrive(frame);
  const std::uint64_t awake = board.vm().interrupts().kept_awake();
  const std::uint64_t sleeps = board.host.clock().sleeps;
  board.vm().wait(on.loop().now());
  CHECK_EQ(board.host.clock().sleeps - sleeps, 0u);
  CHECK_EQ(board.vm().interrupts().kept_awake() - awake, 1u);
  board.vm().wait(on.loop().now());
  CHECK_EQ(board.host.clock().sleeps - sleeps, 1u);
}
} // namespace

TEST_CASE("board sleep: the first processor is interrupted only while it sleeps, and does not "
          "sleep when a frame has come") {
  net::testing::office office;
  hv::testing::board board(office);
  net::machine net(board, {.hostname = "pc"});
  bool ran = false;
  net::run(net, [&](auto& on) {
    ran = true;
    return counts_interrupts(board, on);
  });
  CHECK(ran);
}
