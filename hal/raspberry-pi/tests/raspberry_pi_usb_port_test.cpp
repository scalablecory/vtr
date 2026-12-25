// pi::usb_port on a simulated Pi 3B, whose sockets are on a fast hub: a slow keyboard and a stick
// behind it through usb::sockets, with an interrupt and with a line that never fires, nobody
// plugged in, a hub that is pulled out, a start that fails, a second start and a shutdown.
#include "bench.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <vtr/coro/detached.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/usb/keyboards.hpp>
#include <vtr/usb/sockets.hpp>
#include <vtr/usb/stick.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>
#include <vtr/usb/testing/sim_storage.hpp>

using namespace pi_tests;
namespace pi = vtr::raspberry_pi;
using time::milliseconds;
using time::seconds;

namespace {

using port_type = pi::usb_port<board_type>;
static_assert(usb::host_controller<port_type> && usb::root_hub<port_type>);
static_assert(usb::translates_transactions<port_type>);

constexpr std::uint8_t key_a = 0x04;

// The Pi with its hub, a slow keyboard in its socket 2 and a stick in its socket 4.
struct bench_type : bench<pi::usb_port> {
  explicit bench_type(const pi::testing::sim_options& how = {}) : bench(pi::usb_interrupt, how) {
    hub.speed = usb::speed::high;
    hub.plug(2, &keyboard);
    hub.plug(4, &disk);
    chip.usb.attach(&hub);
  }
  usb::testing::hub_model hub{4};
  usb::testing::keyboard_model keyboard{usb::speed::low};
  usb::testing::storage_model disk{};
  fixed_buffer_pool<2048, 8> buffers{};
  usb::keyboards<port_type, exec::executor> keys{part, time, buffers};
  usb::stick<port_type, exec::executor> stick{part, time};
  io::cancel_source stop{};
  bool watching = false;
  alignas(64) std::array<std::byte, 512> block{};
};

task<void> watch(bench_type& b) {
  b.watching = true;
  usb::sockets sockets(b.part, b.time, b.buffers, b.keys, b.stick);
  co_await sockets.run(b.stop.token());
  b.watching = false;
}
task<void> until_watched(bench_type& b) {
  while (b.watching)
    co_await b.sleep(milliseconds(10));
}
task<void> wait_for(bench_type& b, std::optional<io::result<usb::key>>& out) {
  out = co_await b.keys.pressed(b.stop.token());
}

task<void> read_back(bench_type& b, std::optional<bool>& out) {
  auto read = co_await b.stick.read_blocks(7, 1, lease::borrow(b.block));
  out = read.status.has_value();
}

// A key is waited for and pressed, and a block goes to the stick and back.
task<void> use(bench_type& b, time::duration late) {
  std::optional<io::result<usb::key>> got;
  start_detached(wait_for(b, got));
  co_await b.sleep(seconds(1));
  CHECK(!got.has_value());
  b.keyboard.type(key_a);
  co_await b.sleep(late);
  REQUIRE(got.has_value());
  REQUIRE(got->has_value());
  CHECK_EQ((*got)->ascii, 'a');

  const auto found = co_await b.stick.find_medium();
  REQUIRE(found.has_value());
  b.block.fill(std::byte{0x5a});
  lease data = lease::borrow(b.block);
  data.commit(512);
  auto written = co_await b.stick.write_blocks(7, std::move(data));
  CHECK(written.status.has_value());
  b.block.fill(std::byte{0});
  std::optional<bool> read;
  start_detached(read_back(b, read));
  CHECK(!read);
  (void)b.part.poll(); // the transfer runs from here on
  CHECK(b.part.next_deadline() - b.time.now() == pi::look_period);
  co_await b.sleep(late);
  CHECK(read == true);
  CHECK(b.block[511] == std::byte{0x5a});
}

} // namespace

TEST_CASE("pi usb port: a slow keyboard and a stick behind the hub, woken by the interrupt") {
  bench_type b;
  b.run([](bench_type& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    CHECK(on.part.ready());
    CHECK(on.chip.usb_has_power());
    start_detached(watch(on));
    co_await on.sleep(seconds(3));
    CHECK_EQ(on.keys.count(), 1u);
    co_await use(on, milliseconds(100));
    on.stop.request_cancel();
    co_await until_watched(on);
    co_await on.keys.close();
  }(b));
  CHECK(b.chip.interrupts(pi::usb_interrupt) > 0);
  CHECK(b.part.facts().split_counts().packets > 0);
}

TEST_CASE("pi usb port: a line that never fires makes answers late, and loses none") {
  bench_type b;
  b.chip.break_line(pi::usb_interrupt);
  b.hub.unplug(2); // a split transaction has no time for that
  b.run([](bench_type& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    start_detached(watch(on));
    for (int i = 0; i < 120 && !on.stick.plugged(); ++i)
      co_await on.sleep(seconds(1));
    REQUIRE(on.stick.plugged());
    const auto found = co_await on.stick.find_medium();
    REQUIRE(found.has_value());
    auto read = co_await on.stick.read_blocks(7, 1, lease::borrow(on.block));
    CHECK(read.status.has_value());
    on.stop.request_cancel();
    co_await until_watched(on);
  }(b));
  CHECK_EQ(b.chip.interrupts(pi::usb_interrupt), 0u);
}

TEST_CASE("pi usb port: with nobody plugged in it starts, and nothing is told") {
  bench_type b;
  b.chip.usb.detach();
  CHECK(b.part.next_deadline() == time::instant::max());
  b.run([](bench_type& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    start_detached(watch(on));
    co_await on.sleep(seconds(3));
    CHECK_EQ(on.keys.count(), 0u);
    CHECK(!on.stick.plugged());
    CHECK(on.part.next_deadline() == time::instant::max());
    on.chip.usb.attach(&on.hub); // and then somebody comes
    co_await on.sleep(seconds(3));
    co_await use(on, milliseconds(100));
    on.stop.request_cancel();
    co_await until_watched(on);
    co_await on.keys.close();
  }(b));
}

TEST_CASE("pi usb port: the hub is pulled out while a key is waited for, and back") {
  bench_type b;
  b.run([](bench_type& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    start_detached(watch(on));
    for (int round = 0; round < 3; ++round) {
      co_await on.sleep(seconds(3));
      co_await use(on, milliseconds(100));
      on.chip.usb.detach();
      co_await on.sleep(seconds(2));
      CHECK_EQ(on.keys.count(), 0u);
      CHECK(!on.stick.plugged());
      on.chip.usb.attach(&on.hub);
    }
    on.stop.request_cancel();
    co_await until_watched(on);
    co_await on.keys.close();
  }(b));
}

TEST_CASE("pi usb port: a shutdown ends every transfer, and a start meets the devices anew") {
  bench_type b;
  b.run([](bench_type& on) -> task<void> {
    for (int round = 0; round < 3; ++round) {
      CHECK_EQ(on.start().words, "");
      start_detached(watch(on));
      co_await on.sleep(seconds(3));
      co_await use(on, milliseconds(100));
      on.part.shutdown();
      CHECK(!on.part.ready());
      CHECK_EQ(on.part.facts().running(), 0u);
      CHECK_EQ(on.chip.mappings.live, 0);
      co_await until_watched(on); // the sockets say of each device that it is gone, and end
      CHECK_EQ(on.keys.count(), 0u);
    }
  }(b));
}

TEST_CASE("pi usb port: without power the reason is the firmware's, and the next start works") {
  bench_type b;
  b.chip.firmware.stuck_power = true;
  ended how = b.start();
  CHECK_EQ(how.words, bcm2835::describe(bcm2835::firmware_refusal::not_changed));
  CHECK(how.code == errc::unsupported);
  CHECK(how.kind == thrown::invalid_argument);
  CHECK(!b.part.ready());
  b.chip.firmware.stuck_power = false;
  CHECK_EQ(b.start().words, "");
}

TEST_CASE("pi usb port: a firmware that is wrong about the power does not stop it") {
  bench_type b;
  b.chip.firmware.domains[bcm2835::power_device::usb_hcd].on = true;
  CHECK_EQ(end_of([&] { (void)b.board.check(); }).words, "");
  b.chip.firmware.unknown_tags = true;
  CHECK_EQ(b.start().words, "");
  CHECK(b.part.ready());
}

TEST_CASE("pi usb port: a controller that does not start says why, and holds nothing") {
  struct row {
    dwc2::testing::sim_options how;
    dwc2::init_error why;
    errc code;
    thrown kind;
  };
  const row rows[] = {
      {{.snpsid = 0}, dwc2::init_error::no_device, errc::not_connected, thrown::io_failure},
      {{.reset_sticks = true},
       dwc2::init_error::reset_timeout,
       errc::timed_out,
       thrown::io_failure},
      {{.mode_sticks = true}, dwc2::init_error::mode_timeout, errc::timed_out, thrown::io_failure},
      {{.external_dma = true},
       dwc2::init_error::unsupported,
       errc::unsupported,
       thrown::invalid_argument},
  };
  for (const row& r : rows) {
    bench_type b({.usb = r.how});
    const ended how = b.start();
    CHECK_EQ(how.words, dwc2::describe(r.why));
    CHECK(how.code == r.code);
    CHECK(how.kind == r.kind);
    CHECK(!b.part.ready());
    CHECK_EQ(b.chip.mappings.live, 0);
  }
}
