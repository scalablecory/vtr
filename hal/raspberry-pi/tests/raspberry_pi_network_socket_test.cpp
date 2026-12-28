// pi::network_socket on a simulated Pi 3B, whose LAN9514 is on the hub that the sockets are on:
// frames both ways beside a keyboard on the one interrupt, a line that never fires, a start that
// breaks at each of its requests, a cable and a chip that are pulled, a chip that needs a reset of
// its socket, a send that is cut, a shutdown, a stop, no memory, and an adapter with CDC-ECM.
#include "bench.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/lan95xx/testing/sim_lan95xx.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/raspberry_pi/network_socket.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/usb/keyboards.hpp>
#include <vtr/usb/sockets.hpp>
#include <vtr/usb/testing/next_port.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

using namespace pi_tests;
namespace pi = vtr::raspberry_pi;
using time::milliseconds;
using time::seconds;
using usb::testing::breaks;

namespace {

using port_type = pi::usb_port<board_type>;
using chip_model = usb::testing::breaking<lan95xx::testing::lan95xx_model>;
using ecm_model = usb::testing::breaking<usb::testing::ecm_model>;
template <class Adapter>
using socket_type = pi::network_socket<port_type, board_type, exec::executor, Adapter>;
static_assert(io::packet_device<socket_type<pi::own_chip>>);
static_assert(io::packet_device<socket_type<pi::ecm_adapter>>);
static_assert(io::link_device<socket_type<pi::own_chip>>);

constexpr std::uint8_t key_a = 0x04;

usb::testing::bytes frame_of(std::uint8_t what, std::size_t length = 60) {
  return usb::testing::bytes(length, std::byte{what});
}

// The Pi with its hub: the chip in its socket 1, as on the board, and a slow keyboard in socket 3.
template <class Adapter>
struct bench_of : bench<pi::usb_port> {
  explicit bench_of(const lan95xx::testing::model_options& how =
                        {.eeprom_mac = io::mac_address::broadcast(), .bulk_packet = 512})
      : bench(pi::usb_interrupt), lan(how) {
    lan.speed = hub.speed = usb::speed::high;
    hub.plug(3, &keyboard);
    chip.usb.attach(&hub);
  }
  ~bench_of() {
    for (const char* broken : lan.violations)
      std::fprintf(stderr, "  the driver of the network chip broke a rule: %s\n", broken);
    CHECK(lan.violations.empty());
  }

  // The USB port and the sockets until `stop`, with the network and the keyboards on them.
  task<void> watch() {
    ++running;
    usb::sockets sockets(part, time, buffers, network, keys);
    co_await sockets.run(stop.token());
    --running;
  }
  // Receives until `stop`, as a network stack does.
  task<void> listen() {
    ++running;
    while (!stop.token().requested()) {
      bool lost = false;
      try {
        auto got = co_await network.receive(buffers.try_acquire(), stop.token());
        if (got.status)
          heard.push_back(std::to_integer<std::uint8_t>(got.buffer.bytes()[20]));
      } catch (const vtr::io_failure& e) {
        lost = true;
        ++losses;
        CHECK(e.code() == errc::not_connected || e.code() == errc::io_failure);
      } catch (const vtr::invalid_argument&) { // no buffer
        lost = true;
      } catch (const vtr::state_conflict&) { // the port was shut down
        lost = true;
      }
      if (lost)
        co_await io::pause_until(time, time.now() + milliseconds(20), stop.token());
    }
    --running;
  }
  void begin() {
    start_detached(watch());
    start_detached(listen());
  }
  task<void> end() {
    stop.request_cancel();
    for (int i = 0; i < 1000 && running != 0; ++i)
      co_await sleep(milliseconds(10));
    CHECK_EQ(running, 0);
    co_await keys.close();
  }
  // Until the chip runs; false after `limit`.
  task<bool> up(time::duration limit = seconds(10)) {
    const auto enough = time.now() + limit;
    while (!network.running() && time.now() < enough)
      co_await sleep(milliseconds(10));
    co_return network.running();
  }
  io::outcome<void> send(std::uint8_t what, std::uint32_t length = 60) {
    lease frame = buffers.try_acquire();
    REQUIRE(!frame.empty());
    for (std::byte& b : frame.append(length))
      b = std::byte{what};
    return network.try_transmit(std::move(frame));
  }
  // A frame to the PC at the other end, and one from it.
  task<void> talk(std::uint8_t what, time::duration late = milliseconds(200)) {
    CHECK(send(what).has_value());
    co_await sleep(late);
    REQUIRE(!lan.from_host.empty());
    CHECK(lan.from_host.back() == frame_of(what));
    lan.to_host.push_back(frame_of(what));
    co_await sleep(late);
    REQUIRE(!heard.empty());
    CHECK_EQ(heard.back(), what);
  }

  usb::testing::hub_model hub{4};
  chip_model lan;
  usb::testing::keyboard_model keyboard{usb::speed::low};
  fixed_buffer_pool<2048, 12> buffers{};
  socket_type<Adapter> network{part, board, time, buffers};
  usb::keyboards<port_type, exec::executor> keys{part, time, buffers};
  io::cancel_source stop{};
  int running = 0;
  unsigned losses = 0;
  std::vector<std::uint8_t> heard;
};
struct bench_type : bench_of<pi::own_chip> {
  bench_type() { hub.plug(1, &lan); }
};

task<void> type_and_read(auto& b, std::optional<char>& out) {
  const auto key = co_await b.keys.pressed(b.stop.token());
  if (key)
    out = key->ascii;
}

// NETWORK_CONNECTION (CDC 1.2, 6.3.1): the cable is out, in, and out.
task<void> tell_of_cable(auto& on, ecm_model& adapter) {
  for (const bool in : {false, true, false}) {
    usb::testing::bytes said(8);
    said[0] = std::byte{0xa1};
    said[2] = std::byte{in};
    adapter.notifications.push_back(said);
    co_await on.sleep(milliseconds(1500));
    CHECK_EQ(on.network.link_up(), in);
  }
}

} // namespace

TEST_CASE("pi network socket: frames both ways, and a keyboard on the same interrupt") {
  bench_type b;
  b.run([](bench_type& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    CHECK_EQ(end_of([&] { on.network.start(); }).words, "");
    CHECK(on.network.mac() == io::mac_address{{0xb8, 0x27, 0xeb, 0xff, 0xee, 0x42}});
    CHECK(!on.network.at() && !on.network.running());
    CHECK(end_of([&] { (void)on.send(1); }).code == errc::not_connected);
    on.begin();
    const bool up = co_await on.up();
    REQUIRE(up);
    CHECK(on.network.at() == (usb::socket{{1, 1}}));
    CHECK_EQ(on.network.stats().starts, 1u);
    CHECK_EQ(on.network.stats().failures, 0u);
    co_await on.sleep(seconds(1));
    CHECK(on.network.link_up());
    CHECK_EQ(on.keys.count(), 1u);
    for (std::uint8_t round = 1; round <= 5; ++round) {
      std::optional<char> typed;
      start_detached(type_and_read(on, typed));
      on.keyboard.type(key_a);
      co_await on.talk(round);
      CHECK(typed == 'a');
    }
    co_await on.end();
  }(b));
  CHECK_EQ(b.heard.size(), 5u);
  CHECK(b.chip.interrupts(pi::usb_interrupt) > 0);
  CHECK(b.lan.reg(lan95xx::reg::addrl) == 0xffeb27b8u);
  CHECK_EQ(b.network.stats().resets, 0u);
}

TEST_CASE("pi network socket: with a line that never fires frames are late, and none is lost") {
  bench_type b;
  b.chip.break_line(pi::usb_interrupt);
  b.hub.unplug(3); // a split transaction has no time for that
  b.run([](bench_type& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    on.network.start();
    on.begin();
    const bool up = co_await on.up(seconds(120));
    REQUIRE(up);
    for (std::uint8_t round = 1; round <= 5; ++round)
      co_await on.talk(round, seconds(1));
    co_await on.end();
  }(b));
  CHECK_EQ(b.heard.size(), 5u);
  CHECK_EQ(b.chip.interrupts(pi::usb_interrupt), 0u);
}

TEST_CASE("pi network socket: a start that breaks at any of its requests is made again") {
  unsigned most = 0;
  for (const breaks how : {breaks::stall, breaks::error, breaks::lost_answer, breaks::silent}) {
    bool reached = true;
    for (unsigned at = 0; reached; at += how == breaks::silent ? 5 : 1) {
      bench_type b;
      b.lan.how = how;
      b.lan.at = at;
      b.run([](bench_type& on, bool& out_reached) -> task<void> {
        CHECK_EQ(on.start().words, "");
        on.network.start();
        on.begin();
        co_await on.sleep(milliseconds(1500));
        out_reached = on.lan.seen > on.lan.at;
        if (on.lan.how == breaks::silent) {
          out_reached = !on.network.running(); // the looks at the cable after a start do not count
          co_await on.sleep(seconds(20));      // each request takes its limit
          on.hub.unplug(1); // the hub gave it up, if it was mute from the first on
          co_await on.sleep(seconds(1));
          on.lan.how = breaks::never;
          on.hub.plug(1, &on.lan);
        }
        const bool up = co_await on.up(seconds(20));
        REQUIRE(up);
        co_await on.talk(7);
        CHECK_EQ(on.keys.count(), 1u); // and the neighbour has not noticed
        co_await on.end();
      }(b, reached));
      most = at;
    }
  }
  CHECK(most > 30); // a start has more requests than that
}

TEST_CASE("pi network socket: a chip that does not come out of its reset has its socket reset") {
  bench_type b;
  b.lan.o_.lite_reset_sticks = true;
  b.run([](bench_type& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    on.network.start();
    on.begin();
    unsigned resets = 0;
    for (int i = 0; i < 6000 && (resets = on.network.stats().resets) == 0; ++i)
      co_await on.sleep(milliseconds(10));
    CHECK_EQ(resets, 1u);
    CHECK_EQ(on.network.stats().failures, 3u);
    CHECK(on.network.last_failure() == io::error::timed_out);
    const unsigned before = on.hub.resets;
    on.lan.o_.lite_reset_sticks = false; // the reset of its socket helps
    const bool up = co_await on.up();
    REQUIRE(up);
    CHECK_EQ(on.hub.resets, before + 1);
    CHECK_EQ(on.network.stats().resets, 1u);
    CHECK_EQ(on.keys.count(), 1u);
    co_await on.talk(3);
    co_await on.end();
  }(b));
}

TEST_CASE("pi network socket: the cable is pulled out and put back") {
  bench_type b;
  b.run([](bench_type& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    on.network.start();
    on.begin();
    const bool up = co_await on.up();
    REQUIRE(up);
    co_await on.sleep(seconds(1));
    while (on.network.link_changed()) {
    }
    const unsigned losses = on.losses;
    for (const bool in : {false, true, false, true}) {
      on.lan.set_cable(in);
      const auto told = co_await io::link_change(on.network, on.time);
      REQUIRE(told.has_value());
      CHECK_EQ(*told, in);
      CHECK_EQ(on.network.link_up(), in);
      CHECK(on.network.running());
    }
    co_await on.talk(9);
    CHECK_EQ(on.losses, losses); // a receive goes on waiting
    CHECK_EQ(on.network.stats().starts, 1u);
    co_await on.end();
  }(b));
}

TEST_CASE("pi network socket: the chip is gone at any moment, and comes back") {
  bench_type b;
  b.run([](bench_type& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    on.network.start();
    on.begin();
    for (int later = 0; later < 1200; later += 35) { // from its first request to a while after
      co_await on.sleep(milliseconds(later));
      if (on.network.running())
        CHECK(on.send(2).has_value()); // on its way when the chip goes
      on.hub.unplug(1);
      co_await on.sleep(milliseconds(1500));
      CHECK(!on.network.at() && !on.network.running() && !on.network.link_up());
      CHECK(on.network.last_failure() == io::error::not_connected);
      CHECK(end_of([&] { (void)on.send(1); }).code == errc::not_connected);
      on.hub.plug(1, &on.lan);
    }
    const bool up = co_await on.up();
    REQUIRE(up);
    co_await on.talk(5);
    CHECK_EQ(on.network.stats().resets, 0u);
    CHECK_EQ(on.keys.count(), 1u);
    co_await on.end();
  }(b));
  CHECK(b.losses > 0);
}

TEST_CASE("pi network socket: a send that is cut inside its frame has the chip started again") {
  bench_type b;
  b.run([](bench_type& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    on.network.start();
    on.begin();
    const bool up = co_await on.up();
    REQUIRE(up);
    on.lan.take_out_packets = 1;
    CHECK(on.send(4, 1200).has_value());
    co_await on.sleep(milliseconds(2100)); // the send's limit
    on.lan.take_out_packets = -1;
    co_await on.sleep(seconds(1));
    CHECK_EQ(on.network.facts().stats().tx_cut, 1u);
    CHECK_EQ(on.network.stats().starts, 2u);
    CHECK_EQ(on.network.stats().failures, 0u);
    co_await on.talk(6);
    co_await on.end();
  }(b));
}

TEST_CASE("pi network socket: a shutdown of the port, and the next start") {
  bench_type b;
  b.run([](bench_type& on) -> task<void> {
    on.network.start();
    start_detached(on.listen());
    for (std::uint8_t round = 1; round <= 3; ++round) {
      CHECK_EQ(on.start().words, "");
      start_detached(on.watch());
      const bool up = co_await on.up();
      REQUIRE(up);
      co_await on.sleep(seconds(1));
      CHECK(on.network.link_up());
      co_await on.talk(round);
      on.part.shutdown();
      co_await on.sleep(seconds(2)); // the sockets say that it is gone, and end
      CHECK_EQ(on.running, 1);       // listen()
      CHECK(!on.network.at() && !on.network.running());
    }
    co_await on.end();
  }(b));
}

TEST_CASE("pi network socket: a stop at any moment ends it, with each buffer but the driver's") {
  for (int at = 0; at < 1000; at += 25) {
    bench_type b;
    b.run([](bench_type& on, int when) -> task<void> {
      CHECK_EQ(on.start().words, "");
      on.network.start();
      on.begin();
      co_await on.sleep(milliseconds(when));
      const auto asked = on.time.now();
      co_await on.end();
      CHECK(on.time.now() - asked < seconds(1));
      CHECK(on.buffers.available() >= 11);
    }(b, at));
  }
}

TEST_CASE("pi network socket: the firmware does not say the address, and nobody asks for it") {
  bench_type b;
  b.chip.firmware.unknown_tags = true;
  const ended how = end_of([&] { b.network.start(); });
  CHECK(how.code == errc::unsupported);
  CHECK(how.kind == thrown::invalid_argument);
  b.run([](bench_type& on) -> task<void> {
    on.chip.firmware.unknown_tags = false;
    CHECK_EQ(on.start().words, "");
    on.begin(); // the chip has no address of its own
    co_await on.sleep(seconds(10));
    CHECK(!on.network.running());
    CHECK(on.network.last_failure() == io::error::invalid_argument);
    CHECK(on.network.stats().failures > 3);
    CHECK_EQ(on.network.stats().resets, 0u); // which would not help
    on.network.start();
    const bool up = co_await on.up();
    CHECK(up);
    co_await on.end();
  }(b));
}

TEST_CASE("pi network socket: without memory it waits for some, and resets nothing") {
  bench_type poor;
  poor.run([](bench_type& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    on.network.start();
    start_detached(on.watch());
    while (!on.network.at())
      co_await on.sleep(milliseconds(1));
    {
      std::vector<lease> held;
      while (on.buffers.available() != 0)
        held.push_back(on.buffers.try_acquire());
      co_await on.sleep(seconds(10));
      CHECK(!on.network.running());
      CHECK(on.network.last_failure() == io::error::no_buffer_space);
      const unsigned failures = on.network.stats().failures;
      const refused_frames::emptied_pool none; // and not even a frame for a start
      for (int i = 0; i < 300; ++i)
        co_await io::pause_until(on.time, on.time.now() + milliseconds(10), {});
      CHECK(on.network.stats().failures > failures);
    }
    const bool up = co_await on.up();
    CHECK(up);
    CHECK_EQ(on.network.stats().resets, 0u);
    on.hub.unplug(1); // and now its frames are refused, from the loss on
    {
      const refused_frames::emptied_pool none;
      for (int i = 0; i < 300; ++i)
        co_await io::pause_until(on.time, on.time.now() + milliseconds(10), {});
      on.hub.plug(1, &on.lan);
      for (int i = 0; i < 300; ++i)
        co_await io::pause_until(on.time, on.time.now() + milliseconds(10), {});
    }
    const bool again = co_await on.up();
    CHECK(again);
    co_await on.end();
  }(poor));
}

TEST_CASE("pi network socket: an adapter with CDC-ECM, whose function is in its second half") {
  bench_of<pi::ecm_adapter> bench;
  ecm_model adapter;
  ecm_model other{usb::testing::ecm_options{.mac = {{0x02, 0, 0, 0, 0, 0x77}}}};
  ecm_model modem; // a communications device in two configurations, and no adapter in either
  modem.configurations[1] = modem.configurations[0];
  for (const ecm_model* each : {&adapter, &other, &modem}) {
    REQUIRE(each->device_descriptor[4] == std::byte{usb::cdc::class_communications});
    REQUIRE(each->configurations.size() == 2);
  }
  bench.hub.speed = usb::speed::full; // as QEMU's
  bench.hub.plug(2, &modem);
  bench.hub.unplug(3);
  bench.run([](auto& on, ecm_model& mine, ecm_model& strange) -> task<void> {
    CHECK_EQ(on.start().words, "");
    CHECK_EQ(end_of([&] { on.network.start(); }).words, "");
    CHECK_EQ(on.chip.firmware.messages, 2u); // for the USB port, and none for an address
    on.begin();
    co_await on.sleep(seconds(5));
    CHECK(!on.network.running() && !on.network.at());
    CHECK_EQ(on.network.stats().refused, 1u);
    CHECK(on.network.last_failure() == io::error::unsupported);

    for (int round = 0; round < 3; ++round) {
      on.hub.plug(1, &mine);
      const bool up = co_await on.up();
      REQUIRE(up);
      CHECK(on.network.mac() == mine.o_.mac);
      CHECK(on.network.link_up());
      CHECK(on.send(8).has_value());
      mine.to_host.push_back(frame_of(8));
      co_await on.sleep(milliseconds(200));
      REQUIRE(!mine.from_host.empty() && !on.heard.empty());
      CHECK(mine.from_host.back() == frame_of(8));
      CHECK_EQ(on.heard.size(), static_cast<std::size_t>(round + 1));

      on.hub.unplug(1);
      co_await on.sleep(seconds(1));
      CHECK(!on.network.facts().ready()); // the driver was told to let go
      on.hub.plug(1, &strange);           // the stack has the first one's address
      co_await on.sleep(seconds(3));
      CHECK(!on.network.running());
      CHECK(on.network.last_failure() == io::error::address_unavailable);
      on.hub.unplug(1);
      co_await on.sleep(seconds(1));
    }
    CHECK_EQ(on.network.stats().resets, 0u);
    co_await on.end();
  }(bench, adapter, other));
}

TEST_CASE("pi network socket: an adapter that waited is taken after one with another address") {
  bench_of<pi::ecm_adapter> bench;
  ecm_model first, waits; // with one address
  ecm_model strange{usb::testing::ecm_options{.mac = {{0x02, 0, 0, 0, 0, 0x77}}}};
  bench.hub.speed = usb::speed::full;
  bench.hub.plug(1, &first);
  bench.run([](auto& on, ecm_model& next, ecm_model& other) -> task<void> {
    CHECK_EQ(on.start().words, "");
    on.begin();
    const bool up = co_await on.up();
    REQUIRE(up);
    on.hub.plug(2, &next);
    on.hub.plug(3, &other); // the one that is offered first
    co_await on.sleep(seconds(2));
    CHECK(on.network.at() == (usb::socket{{1, 1}}));
    on.hub.unplug(1);
    co_await on.sleep(milliseconds(500));
    const bool again = co_await on.up();
    REQUIRE(again);
    CHECK(on.network.at() == (usb::socket{{1, 2}}));
    CHECK_EQ(on.network.stats().refused, 1u);
    co_await on.end();
  }(bench, waits, strange));
}

TEST_CASE("pi network socket: an adapter without a hub, in a board's one port, comes and goes") {
  bench_of<pi::ecm_adapter> bench;
  ecm_model adapter;
  bench.chip.usb.detach();
  bench.run([](auto& on, ecm_model& mine) -> task<void> {
    CHECK_EQ(on.start().words, "");
    on.begin();
    for (std::uint8_t round = 1; round <= 3; ++round) {
      on.chip.usb.attach(&mine);
      const bool up = co_await on.up();
      REQUIRE(up);
      CHECK(on.network.at().has_value());
      mine.to_host.push_back(frame_of(round));
      co_await on.sleep(milliseconds(200));
      REQUIRE(!on.heard.empty());
      CHECK_EQ(on.heard.back(), round);
      on.chip.usb.detach();
      unsigned noticed = 0; // by the driver, before the sockets say so
      for (int i = 0; i < 1000; ++i) {
        co_await on.sleep(milliseconds(1));
        if (on.network.facts().gone()) {
          ++noticed;
          CHECK(!on.network.running());
        }
      }
      CHECK(noticed > 0);
      CHECK(!on.network.at());
    }
    co_await on.end();
  }(bench, adapter));
}

TEST_CASE("pi network socket: an adapter's word of its cable is heard, after a shutdown too") {
  bench_of<pi::ecm_adapter> bench;
  ecm_model adapter;
  bench.hub.speed = usb::speed::full;
  bench.hub.plug(1, &adapter);
  bench.run([](auto& on, ecm_model& mine) -> task<void> {
    for (int round = 0; round < 3; ++round) {
      CHECK_EQ(on.start().words, "");
      start_detached(on.watch());
      const bool up = co_await on.up();
      REQUIRE(up);
      co_await tell_of_cable(on, mine);
      on.part.shutdown();
      co_await on.sleep(seconds(2));
      CHECK(!on.network.running());
    }
    co_await on.end();
  }(bench, adapter));
}

namespace {

// The network socket as a taker whose run() is the test's.
template <class Network>
struct by_hand {
  Network* it;
  bool connected(usb::socket at, const usb::device& found, std::span<const std::byte> all) {
    return it->connected(at, found, all);
  }
  task<void> disconnected(usb::socket at) { return it->disconnected(at); }
};
task<void> watch_by_hand(auto& on) {
  ++on.running;
  by_hand one{&on.network};
  usb::sockets sockets(on.part, on.time, on.buffers, one);
  co_await sockets.run(on.stop.token());
  --on.running;
}
task<void> serve_by_hand(auto& on, io::cancel_token stop) {
  ++on.running;
  co_await on.network.run(stop);
  --on.running;
}

} // namespace

TEST_CASE("pi network socket: a program that runs it beside the sockets, which do, panics") {
  const auto [died, words] = testing::panics_with([] {
    bench_type b;
    b.run([](bench_type& on) -> task<void> {
      CHECK_EQ(on.start().words, "");
      start_detached(on.watch());
      co_await on.sleep(milliseconds(10));
      io::cancel_source over;
      over.request_cancel(); // it would end at once
      co_await serve_by_hand(on, over.token());
      co_await on.end();
    }(b));
  });
  CHECK(died);
  CHECK(std::string_view(words).find("usb::sockets does it") != std::string_view::npos);
}

TEST_CASE("pi network socket: a cable is followed after an adapter that said nothing of its own") {
  bench_of<pi::ecm_adapter> bench;
  ecm_model silent{usb::testing::ecm_options{.notify_endpoint = false}};
  ecm_model adapter; // with the same address
  bench.hub.speed = usb::speed::full;
  bench.hub.plug(1, &silent);
  bench.run([](auto& on, ecm_model& next) -> task<void> {
    CHECK_EQ(on.start().words, "");
    start_detached(watch_by_hand(on));
    io::cancel_source first;
    start_detached(serve_by_hand(on, first.token()));
    const bool up = co_await on.up();
    REQUIRE(up);
    first.request_cancel();
    co_await on.sleep(seconds(1));
    // This one finds an adapter that runs, and has no such words.
    start_detached(serve_by_hand(on, on.stop.token()));
    co_await on.sleep(seconds(1));
    CHECK(on.network.running() && on.network.link_up());
    on.hub.unplug(1);
    co_await on.sleep(seconds(1));
    on.hub.plug(1, &next);
    const bool again = co_await on.up();
    REQUIRE(again);
    co_await tell_of_cable(on, next);
    co_await on.end();
  }(bench, adapter));
}
