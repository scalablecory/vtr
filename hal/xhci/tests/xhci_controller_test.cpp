// xhci::controller on a simulated PC: a start against each thing that a controller can do in it,
// a stick and a keyboard through usb::sockets with an interrupt, with one that never fires, by MSI
// and without any, a controller that is pulled out, that reports an error or does not halt, and a
// shutdown. After each case it has given back all memory and mappings, does no DMA, and broke no
// rule of the model.
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/pci/testing/sim_pc.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/hid_keyboard.hpp>
#include <vtr/usb/sockets.hpp>
#include <vtr/usb/stick.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>
#include <vtr/usb/testing/sim_storage.hpp>
#include <vtr/xhci/controller.hpp>
#include <vtr/xhci/testing/sim_pc.hpp>

#include <array>
#include <optional>
#include <string>

using namespace vtr;
using io::testing::thrown;
using xhci::controller_error;
using xhci::init_error;

namespace {

using time::milliseconds;
using time::seconds;

using pc_type = xhci::testing::sim_pc<
    pci::testing::sim_pc<sim::world, xhci::testing::host_dma, xhci::testing::host_dma_ref>>;
using usb_type = xhci::controller<pc_type, exec::executor>;

constexpr unsigned stick_port = 5, keyboard_port = 6; // of USB 2

// How a start ended: the code (nothing: it worked), the kind that was thrown, and its words.
struct ended {
  std::optional<errc> code{};
  thrown kind = thrown::none;
  std::string words{};
};

ended start(usb_type& usb, std::optional<pci::address> place, xhci::controller_options options) {
  ended how;
  try {
    usb.start(place, options);
  } catch (const failure& e) {
    how = {e.code(), io::testing::kind_of(e), e.what()};
  }
  return how;
}

// Takes the keyboard, and reads its reports itself.
struct typist {
  usb_type* usb;
  exec::executor* time;
  usb::device device{};
  std::optional<usb::hid::keyboard_function> found{};
  std::array<std::byte, 64> report{};

  bool connected(usb::socket, const usb::device& met, std::span<const std::byte> configuration) {
    const auto keyboard = usb::hid::find_keyboard(configuration);
    if (!keyboard)
      return false;
    device = met;
    found = keyboard;
    return true;
  }
  task<void> disconnected(usb::socket) {
    found.reset();
    co_return;
  }
  // One report, however long nobody types.
  task<void> read(std::optional<io::completion<std::size_t>>& out) {
    auto set = co_await usb::control(*usb, *time, device.ep0,
                                     usb::set_configuration(found->configuration), lease{}, {});
    CHECK(set.status.has_value());
    usb::pipe pipe = usb::endpoint_pipe(device.address, found->in, device.speed);
    out = co_await usb::submit(*usb, pipe, lease::borrow(std::span(report).first(8)), {});
  }
};

// A PC with a stick and a keyboard, a program's loop, and what each case has at its end.
struct bench {
  explicit bench(bool msix = true, bool silent = false) : pc(world, {}, msix, silent) {
    pc.chip.attach(stick_port, &disk);
    pc.chip.attach(keyboard_port, &keyboard);
  }
  ~bench() {
    usb.shutdown();
    clean();
    for (const auto& broken : pc.chip.violations)
      std::fprintf(stderr, "  the driver broke a rule: %s\n", broken.c_str());
    CHECK(pc.chip.violations.empty());
    CHECK_EQ(pc.chip.faults, 0u);
    CHECK_EQ(pc.mappings().mismatched, 0);
  }
  bench(const bench&) = delete;
  bench& operator=(const bench&) = delete;

  // Nothing is left of the controller.
  void clean() {
    CHECK_EQ(pc.mappings().live(), 0);
    CHECK(!pc.chip.bus_master);
    CHECK(!usb.ready());
    CHECK(!usb.facts().wedged());
  }

  sim::world world{};
  sim::virtual_clock clock{world};
  exec::executor time{time::clock_ref(clock)};
  usb::testing::storage_model disk{};
  usb::testing::keyboard_model keyboard{usb::speed::low};
  pc_type pc;
  usb_type usb{pc, time};
  xhci::controller_options options{.interrupt = pc.line(0)};
  fixed_buffer_pool<4096, 8> buffers{};
  alignas(64) std::array<std::byte, 512> block{};
  typist typing{&usb, &time};
  io::cancel_source stop{};
  bool watching = false;

  ended start() { return ::start(usb, pc.place(0), options); }
  void run(task<void> work) { exec::run(time, std::move(work), world, pc, usb); }
  task<void> sleep(time::duration t) { co_await io::pause_until(time, time.now() + t, {}); }
};

// Watches the sockets until b.stop, or until the controller stops.
template <class Stick>
task<void> watch(bench& b, Stick& stick) {
  b.watching = true;
  usb::sockets sockets(b.usb, b.time, b.buffers, b.typing, stick);
  co_await sockets.run(b.stop.token());
  b.watching = false;
}

// Writes a block to the stick and reads it back.
template <class Stick>
task<void> use(bench& b, Stick& stick, std::byte value) {
  const auto found = co_await stick.find_medium();
  REQUIRE(found.has_value());
  b.block.fill(value);
  lease data = lease::borrow(b.block);
  data.commit(512);
  auto written = co_await stick.write_blocks(7, std::move(data));
  REQUIRE(written.status.has_value());
  b.block.fill(std::byte{0});
  auto read = co_await stick.read_blocks(7, 1, lease::borrow(b.block));
  REQUIRE(read.status.has_value());
  CHECK(b.block[511] == value);
}

// The devices are found, the stick is used and a key is waited for, then all is stopped.
task<void> all_works(bench& b) {
  CHECK_EQ(b.start().words, "");
  CHECK(b.usb.ready());
  CHECK(b.usb.next_deadline() == time::instant::max()); // the processor may sleep
  usb::stick stick(b.usb, b.time);
  start_detached(watch(b, stick));
  co_await b.sleep(seconds(2));
  REQUIRE(stick.plugged());
  co_await use(b, stick, std::byte{0x5a});
  REQUIRE(b.typing.found.has_value());
  std::optional<io::completion<std::size_t>> report;
  start_detached(b.typing.read(report));
  co_await b.sleep(seconds(3));
  CHECK(!report);
  CHECK(b.usb.next_deadline() - b.time.now() ==
        (b.options.interrupt ? xhci::status_period : xhci::poll_period));
  b.keyboard.type(0x04);
  co_await b.sleep(seconds(1));
  REQUIRE(report.has_value());
  CHECK(report->status.has_value());
  CHECK(b.typing.report[2] == std::byte{0x04});
  b.stop.request_cancel();
  while (b.watching)
    co_await b.sleep(milliseconds(10));
  b.usb.shutdown();
  b.clean();
}

// A clock that goes on by itself, as a real one does while a driver waits.
struct running_clock {
  time::instant at{};
  time::instant now() noexcept { return at += time::microseconds(100); }
};

} // namespace

TEST_CASE("xhci controller: each error has words, a code and a kind") {
  CHECK_EQ(testing::error_text_fault(controller_error::nobody, controller_error::no_interrupts),
           "");
  CHECK(xhci::to_errc(controller_error::nobody) == errc::not_connected);
  CHECK(xhci::to_errc(controller_error::no_interrupts) == errc::unsupported);
  CHECK(xhci::to_errc(init_error::no_device) == errc::not_connected);
  CHECK(xhci::to_errc(init_error::unsupported) == errc::unsupported);
  CHECK(xhci::to_errc(init_error::reset_timeout) == errc::timed_out);
  CHECK(xhci::to_errc(init_error::halt_timeout) == errc::timed_out);
  CHECK(xhci::to_errc(init_error::no_memory) == errc::no_space);
}

TEST_CASE("xhci controller: a stick and a keyboard, woken by MSI-X") {
  bench b;
  CHECK(b.pc.first(xhci::is_controller) == b.pc.place(0));
  b.run(all_works(b));
  CHECK(b.pc.interrupts(0) > 0);
}

TEST_CASE("xhci controller: the same by MSI, for a controller without MSI-X") {
  bench b(false);
  b.run(all_works(b));
  CHECK(b.pc.interrupts(0) > 0);
}

TEST_CASE("xhci controller: one that sends no interrupts says so, and works polled") {
  bench b(true, true);
  const ended how = b.start();
  CHECK(how.code == errc::unsupported);
  CHECK(how.kind == thrown::invalid_argument);
  CHECK_EQ(how.words, xhci::describe(controller_error::no_interrupts));
  b.clean();
  b.options.interrupt = {};
  b.run(all_works(b));
}

TEST_CASE("xhci controller: a line that never fires makes answers late, and loses none") {
  bench b;
  b.pc.break_line(0);
  b.run([](bench& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    usb::stick stick(on.usb, on.time);
    start_detached(watch(on, stick));
    for (int i = 0; i < 60 && !stick.plugged(); ++i)
      co_await on.sleep(seconds(1));
    REQUIRE(stick.plugged());
    co_await use(on, stick, std::byte{0x77});
    REQUIRE(on.typing.found.has_value());
    on.keyboard.type(0x05);
    std::optional<io::completion<std::size_t>> report;
    start_detached(on.typing.read(report));
    co_await on.sleep(seconds(5));
    CHECK(report.has_value());
    on.stop.request_cancel();
    while (on.watching)
      co_await on.sleep(milliseconds(10));
  }(b));
  CHECK_EQ(b.pc.interrupts(0), 0u);
}

TEST_CASE("xhci controller: an interrupt that was another device's changes nothing") {
  bench b;
  b.run([](bench& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    for (int i = 0; i < 100; ++i) {
      CHECK(!on.usb.poll() || i == 0);
      co_await on.sleep(milliseconds(1));
    }
    CHECK(on.usb.ready());
    CHECK_EQ(on.usb.facts().stats().stray_events, 0u);
  }(b));
}

TEST_CASE("xhci controller: nobody at the place") {
  bench b;
  ended how = start(b.usb, std::nullopt, b.options);
  CHECK(how.code == errc::not_connected);
  CHECK(how.kind == thrown::io_failure);
  CHECK_EQ(how.words, xhci::describe(controller_error::nobody));
  how = start(b.usb, b.pc.place(9), b.options); // an empty slot
  CHECK(how.code == errc::not_connected);
  CHECK(how.kind == thrown::io_failure);
}

TEST_CASE("xhci controller: a start that fails says why, holds nothing, and the next one works") {
  struct row {
    void (*fault)(pc_type&, bool on);
    init_error why;
    errc code;
    thrown kind;
    time::duration least;
  };
  const row rows[] = {
      {[](pc_type& pc, bool on) { pc.chip.hcrst_sticks = on; }, init_error::reset_timeout,
       errc::timed_out, thrown::io_failure, seconds(1)},
      {[](pc_type& pc, bool on) { pc.chip.cnr_sticks = on; }, init_error::reset_timeout,
       errc::timed_out, thrown::io_failure, seconds(1)},
      {[](pc_type& pc, bool on) { pc.mappings().refuse_static = on; },
       init_error::no_memory,
       errc::no_space,
       thrown::out_of_space,
       {}},
  };
  for (const row& r : rows) {
    sim::world world;
    running_clock clock;
    exec::executor time{time::clock_ref(clock)};
    pc_type pc(world);
    usb_type usb(pc, time);
    r.fault(pc, true);
    const time::instant from = clock.at;
    const ended how = start(usb, pc.place(0), {.interrupt = pc.line(0)});
    CHECK_EQ(how.words, xhci::describe(r.why));
    CHECK(how.code == r.code);
    CHECK(how.kind == r.kind);
    CHECK(clock.at - from >= r.least);
    CHECK(clock.at - from < r.least + milliseconds(20));
    CHECK_EQ(pc.mappings().live(), 0);
    CHECK(!pc.chip.bus_master);
    CHECK(!usb.ready());
    r.fault(pc, false);
    CHECK_EQ(start(usb, pc.place(0), {.interrupt = pc.line(0)}).words, "");
    CHECK(usb.ready());
    usb.shutdown();
    CHECK_EQ(pc.mappings().live(), 0);
    CHECK(pc.chip.violations.empty());
  }
}

TEST_CASE("xhci controller: pulled out while a read waits, and back") {
  bench b;
  b.run([](bench& on) -> task<void> {
    for (int round = 0; round < 3; ++round) {
      CHECK_EQ(on.start().words, "");
      usb::stick stick(on.usb, on.time);
      start_detached(watch(on, stick));
      co_await on.sleep(seconds(2));
      REQUIRE(on.typing.found.has_value());
      std::optional<io::completion<std::size_t>> report;
      start_detached(on.typing.read(report));
      co_await on.sleep(milliseconds(10));
      on.pc.pull(0);
      co_await on.sleep(xhci::status_period);
      REQUIRE(report.has_value());
      REQUIRE(!report->status);
      CHECK(report->status.error() == io::error::closed);
      CHECK(!on.usb.ready());
      while (on.watching) // the sockets say of each device that it is gone, and run() ends
        co_await on.sleep(milliseconds(10));
      on.clean();
      CHECK(on.start().code == errc::not_connected);
      on.pc.plug(0);
    }
    CHECK_EQ(on.start().words, "");
  }(b));
}

TEST_CASE("xhci controller: one that reports an error is stopped, and starts again") {
  bench b;
  b.run([](bench& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    on.pc.chip.host_error();
    co_await on.sleep(milliseconds(1));
    CHECK(!on.usb.ready());
    on.clean();
    CHECK_EQ(on.usb.facts().stats().host_errors, 1u);
    CHECK_EQ(on.start().words, "");
    CHECK(on.usb.ready());
  }(b));
}

TEST_CASE("xhci controller: the DMA of one that does not halt is ended, and starts after a reset") {
  sim::world world;
  running_clock clock;
  exec::executor time{time::clock_ref(clock)};
  pc_type pc(world);
  usb_type usb(pc, time);
  CHECK_EQ(start(usb, pc.place(0), {}).words, "");
  pc.chip.halt_sticks = true;
  usb.shutdown();
  CHECK_EQ(usb.facts().stats().halt_timeouts, 1u);
  CHECK(!usb.facts().wedged());
  CHECK(!pc.chip.bus_master);
  CHECK_EQ(pc.mappings().live(), 0);
  // It still runs, on memory that it has no more: it may not use the bus before its reset.
  CHECK(pc.chip.running());
  const ended how = start(usb, pc.place(0), {});
  CHECK(how.code == errc::timed_out);
  CHECK_EQ(how.words, xhci::describe(init_error::halt_timeout));
  CHECK(!pc.chip.bus_master);
  pc.chip.halt_sticks = false;
  CHECK_EQ(start(usb, pc.place(0), {}).words, "");
  CHECK(usb.ready());
  usb.shutdown();
  CHECK_EQ(pc.mappings().live(), 0);
  CHECK(pc.chip.violations.empty());
}

TEST_CASE("xhci controller: a shutdown ends what waits") {
  bench b;
  b.run([](bench& on) -> task<void> {
    CHECK_EQ(on.start().words, "");
    usb::stick stick(on.usb, on.time);
    start_detached(watch(on, stick));
    co_await on.sleep(seconds(2));
    REQUIRE(on.typing.found.has_value());
    std::optional<io::completion<std::size_t>> report;
    start_detached(on.typing.read(report));
    co_await on.sleep(milliseconds(10));
    on.usb.shutdown();
    on.clean();
    co_await on.sleep(milliseconds(1));
    REQUIRE(report.has_value());
    CHECK(report->status.error() == io::error::closed);
    while (on.watching)
      co_await on.sleep(milliseconds(10));
  }(b));
}
