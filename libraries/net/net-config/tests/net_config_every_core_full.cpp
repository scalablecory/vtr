// net::run_on_every_core of a machine without an operating system, whole, with a network card that
// has less room than the cores have to send: what each core gets of it, and what is still on its
// way when all end. The card's part alone is tested in net_config_every_core_card.cpp.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <utility>
#include <vtr/net_config/every_core.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_cores.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::addr;

namespace {

const io::ipv6_endpoint drain_at(io::ipv4_endpoint(addr(20), 9)), // of datagrams
    store_at(io::ipv4_endpoint(addr(20), 90));                    // of a connection

lease filled(std::span<std::byte> room) {
  lease made = lease::borrow(room);
  made.commit(static_cast<std::uint32_t>(room.size()));
  return made;
}

// Another machine, that takes what comes.
struct sink {
  net::testing::office office;
  net::testing::office_cores board{office, 4};
  net::stack& guest = office.add_machine(20);
  std::size_t datagrams = 0, bytes = 0;
  io::cancel_source closes;

  sink() {
    guest.configure({addr(20), 24, {}});
    office.loop.spawn(counts(*this));
    office.loop.spawn(stores(*this));
  }
  ~sink() { office.finish(closes); }
  static task<void> counts(sink& its) {
    auto socket = its.guest.udp6_bind(drain_at.port());
    std::array<std::byte, 2048> room;
    while (true) {
      const auto got = co_await socket.receive_from(lease::borrow(room), its.closes.token());
      if (!got.status)
        co_return;
      ++its.datagrams;
    }
  }
  static task<void> stores(sink& its) {
    auto door = its.guest.tcp6_listen(store_at.port());
    auto from = co_await door.accept(its.closes.token());
    if (!from)
      co_return;
    std::array<std::byte, 4096> room;
    while (true) {
      const auto got = co_await from->read(lease::borrow(room), its.closes.token());
      if (!got.status || *got.status == 0)
        co_return;
      its.bytes += *got.status;
    }
  }
  // Afterwards the card takes frames again, so that an end that waits for that comes too late.
  static task<void> has_card_after(sink& its, time::duration span) {
    if (co_await its.office.loop.sleep_for(span, its.closes.token()))
      its.has_card(100, 1_ms);
  }
  // So many frames at a time, each for so long.
  void has_card(std::uint32_t frames, time::duration each) {
    office.network.seg.config().tx_queue = frames;
    office.network.seg.config().latency = each;
  }
};

struct first_cores { // core 0 alone uses it
  sink* guest;
};

task<void> send_many(auto& net, int count) {
  auto socket = net.bind({io::ipv6_address::any(), 0});
  std::array<std::byte, 100> room{};
  for (int i = 0; i < count; ++i) {
    if (i == 1) // the other machine's hardware address is known then
      (void)co_await net.loop().sleep_for(1_s);
    (void)co_await socket.send_to(filled(room), drain_at);
  }
}

// More datagrams than the card takes, until the end.
task<void> flood(auto& net) {
  auto socket = net.bind({io::ipv6_address::any(), 0});
  std::array<std::byte, 100> room{};
  while (!net.core().stop().requested()) {
    for (int i = 0; i < 20; ++i)
      (void)co_await socket.send_to(filled(room), drain_at);
    (void)co_await net.loop().sleep_for(500_us);
  }
}
// One second of a connection that always has something to send.
task<void> stream(auto& net) {
  io::cancel_source late;
  const exec::executor::deadline limit(net.loop(), late, net.loop().now() + 1_s);
  auto line = co_await net.connect(store_at, late.token());
  if (!line)
    co_return;
  std::array<std::byte, 4096> room{};
  while (!late.requested())
    if (const auto wrote = co_await line->write(filled(room), late.token()); !wrote.status)
      break;
}

} // namespace

TEST_CASE("every core: a connection of the first core has its part of a card that the others keep "
          "full") {
  sink at;
  const first_cores its{&at};
  net::run_on_every_core(
      at.board, {.hostname = "shop"},
      [](auto& net, const first_cores& other) -> task<void> {
        (void)co_await net.loop().sleep_for(10_s);
        if (!net.core().first()) {
          co_await flood(net);
          co_return;
        }
        other.guest->has_card(16, 1_ms); // 16,000 frames in a second
        co_await stream(net);
        net.core().end_all();
      },
      its);
  const std::size_t frames = at.bytes / 1'400;
  std::printf("%zu frames of the connection, %zu datagrams\n", frames, at.datagrams);
  CHECK(frames > 2'300); // 2,070 when core 0's stack is not told that its frames have left
  CHECK(at.datagrams > 2 * frames);
}

TEST_CASE(
    "every core: what the others have sent before the end goes out, though the card is slow") {
  sink at;
  const first_cores its{&at};
  net::run_on_every_core(
      at.board, {.hostname = "shop"},
      [](auto& net, const first_cores& other) -> task<void> {
        (void)co_await net.loop().sleep_for(10_s);
        if (net.core().first())
          other.guest->has_card(2, 20_ms); // 1.8 s for all, longer than the network needs to leave
        else
          co_await send_many(net, 60);
      },
      its);
  at.office.run_for(1_s); // what the card has taken still has its way to go
  CHECK_EQ(at.datagrams, 180u);
}

TEST_CASE("every core: a card that takes no frame any more does not hold up the end for longer "
          "than a network has to leave") {
  sink at;
  const first_cores its{&at};
  const time::instant began = at.office.loop.now();
  at.office.loop.spawn(sink::has_card_after(at, 60_s));
  net::run_on_every_core(
      at.board, {.hostname = "shop"},
      [](auto& net, const first_cores& other) -> task<void> {
        (void)co_await net.loop().sleep_for(10_s);
        if (net.core().first())
          other.guest->has_card(0, 1_ms);
        else
          co_await send_many(net, 60);
      },
      its);
  const time::duration over = at.office.loop.now() - began;
  CHECK(over > 20_s); // it waited
  CHECK(over < 23_s); // 11 s of the program and 10 s for the network
  CHECK_EQ(at.datagrams, 0u);
}
