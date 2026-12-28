// The USB controller as a device. First the model, driven by a program that is written here with
// the data sheet's numbers, and the faults that it has to tell of; then the driver on that model,
// with a host that the test moves, at each moment and with each knob.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/testing/usb_device_model.hpp>
#include <vtr/rp2350/usb_device.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb_device/device.hpp>
#include <vtr/usb_device/serial.hpp>
#include <vtr/usb_device/testing/hand_host.hpp>
#include <vtr/usb_device/testing/running_host.hpp>
#include <vtr/usb_device/testing/wire.hpp>

namespace {

using namespace vtr::usb_device::testing;
using vtr::rp2350::testing::usb_device_model;
using vtr::usb_device::event;
using vtr::usb_device::happened;
namespace usb = vtr::usb;

using driver =
    vtr::rp2350::usb_controller<usb_device_model::register_bus, usb_device_model::memory_bus>;
static_assert(vtr::usb_device::device_controller<driver>);

std::string joined(const std::vector<std::string>& all) {
  std::string text;
  for (const std::string& one : all)
    text += one + "; ";
  return text;
}

// A chip whose block is out of its reset, on a cable.
struct chip {
  usb_device_model model{};
  wire cable{model};
  chip() {
    model.on(cable);
    model.hold_in_reset(false);
  }
  void put(std::uint32_t offset, std::uint32_t value) {
    model.registers().write<std::uint32_t>(offset, value);
  }
  std::uint32_t get(std::uint32_t offset) { return model.registers().read<std::uint32_t>(offset); }
  void store(std::uint32_t offset, std::uint32_t value) {
    model.memory().write<std::uint32_t>(offset, value);
  }
  std::uint32_t load(std::uint32_t offset) { return model.memory().read<std::uint32_t>(offset); }
  // What the data sheet's example does (12.7.4.2.1), with endpoint 1 IN at 0x180.
  void begin_by_hand() {
    for (std::uint32_t at = 0; at < 0x100; at += 4)
      store(at, 0);
    put(0x74, 0x9);              // USB_MUXING: TO_PHY, SOFTCON
    put(0x78, 0xc);              // USB_PWR: VBUS_DETECT and its override
    put(0x40, 0x1);              // MAIN_CTRL: CONTROLLER_EN, PHY_ISO off
    put(0x4c, 0x20000000);       // SIE_CTRL: EP0_INT_1BUF
    put(0x90, 0x11010);          // INTE: BUFF_STATUS, BUS_RESET, SETUP_REQ
    store(0x8, 0xa8000180);      // EP1 IN: enabled, an interrupt for each buffer, bulk
    put(0x4c + 0x2000, 0x10000); // PULLUP_EN, through the alias that sets bits
  }
  void begin(token what, std::uint8_t endpoint, std::string_view text = {}, bool data1 = false) {
    transaction next{.what = what, .address = 0, .endpoint = endpoint};
    next.data.data1 = data1;
    next.data.set(std::as_bytes(std::span(text)));
    cable.begin(next);
  }
  void finish() {
    while (cable.busy())
      cable.pass(1);
    cable.pass(20); // the flags
  }
  outcome run(token what, std::uint8_t endpoint, std::string_view text = {}, bool data1 = false) {
    begin(what, endpoint, text, data1);
    finish();
    return cable.last();
  }
};

constexpr std::string_view asks_for_18{"\x80\x06\x00\x01\x00\x00\x12\x00", 8},
    asks_for_9{"\x80\x06\x00\x02\x00\x00\x09\x00", 8},
    gives_address{"\x00\x05\x05\x00\x00\x00\x00\x00", 8},
    gives_7{"\x21\x20\x00\x00\x00\x00\x07\x00", 8};

TEST_CASE("rp2350 usb model: a program by the data sheet's numbers serves a host") {
  chip pico;
  CHECK_EQ(pico.get(0x40), 0x4u);    // PHY_ISO
  CHECK_EQ(pico.get(0x4c), 0x8000u); // PULLDOWN_EN
  CHECK_EQ(pico.get(0x74), 0x1u);
  CHECK(!pico.cable.sees_device());
  pico.begin_by_hand();
  CHECK(pico.cable.sees_device());
  CHECK_EQ(pico.load(0x8), 0xa8000180u);

  pico.cable.reset(true);
  pico.cable.pass(ticks_per_ms);
  pico.cable.reset(false);
  CHECK(pico.model.interrupts());
  CHECK_EQ(pico.get(0x98), 0x1000u);
  pico.put(0x50, 0x80000); // SIE_STATUS: BUS_RESET is cleared by a one
  CHECK(!pico.model.interrupts());

  CHECK(pico.run(token::setup, 0, asks_for_18).what == answer::ack);
  CHECK_EQ(pico.get(0x50) & 0x20000, 0x20000u);
  CHECK_EQ(pico.load(0), 0x01000680u);
  CHECK_EQ(pico.load(4), 0x00120000u);
  pico.put(0x50, 0x20000);

  CHECK(pico.run(token::in, 1).what == answer::nak);
  pico.store(0x180, 0x64636261); // "abcd"
  pico.store(0x88, 0x8004);      // EP1 IN's buffer control: full, DATA0, 4 bytes
  (void)pico.get(0x4c);
  (void)pico.get(0x4c);
  pico.store(0x88, 0x8404); // and available
  const outcome got = pico.run(token::in, 1);
  REQUIRE(got.what == answer::data);
  CHECK_EQ(got.data.size, 4u);
  CHECK(got.data.bytes[3] == std::byte{'d'});
  CHECK_EQ(pico.get(0x58), 0x4u); // BUFF_STATUS: EP1_IN
  CHECK_EQ(pico.load(0x88), 0x4u);
  pico.put(0x58, 0x4);

  pico.store(0x84, 0x2040); // EP0 OUT: DATA1, 64 bytes
  (void)pico.get(0x4c);
  (void)pico.get(0x4c);
  pico.store(0x84, 0x2440);
  CHECK(pico.run(token::out, 0, "xyz", true).what == answer::ack);
  CHECK_EQ(pico.get(0x58), 0x2u);
  CHECK_EQ(pico.load(0x84), 0xa003u);
  CHECK_EQ(pico.load(0x100) & 0xffffff, 0x7a7978u);
  CHECK_EQ(joined(pico.model.complaints), "");
}

TEST_CASE("rp2350 usb model: it tells of what a program must not do") {
  const auto told = [](const std::function<void(chip&)>& fault) {
    chip pico;
    pico.begin_by_hand();
    pico.model.complaints.clear();
    pico.model.compute(100);
    fault(pico);
    return joined(pico.model.complaints);
  };
  CHECK_EQ(told([](chip& c) { c.store(0x88, 0x8404); }),
           "the available or stall bit in one write with the rest; ");
  CHECK_EQ(told([](chip& c) {
             c.store(0x88, 0x8004);
             c.store(0x88, 0x8404);
           }),
           "the available or stall bit too soon after the rest; ");
  const auto armed = [](chip& c) {
    c.store(0x88, 0x8004);
    c.model.compute(10);
    c.store(0x88, 0x8404);
    c.model.compute(10);
  };
  CHECK_EQ(told([&](chip& c) {
             armed(c);
             c.store(0x1bc, 1);
           }),
           "a buffer written while the controller has it; ");
  CHECK_EQ(told([&](chip& c) {
             armed(c);
             c.store(0x88, 0);
           }),
           "a buffer control written while the controller has the buffer; ");
  CHECK_EQ(told([&](chip& c) {
             armed(c);
             c.store(0x08, 0);
           }),
           "an endpoint closed while the controller has its buffer; ");
  CHECK_EQ(told([&](chip& c) { // EP_ABORT, and its bit in EP_ABORT_DONE, make it right
             armed(c);
             c.put(0x60, 0x4);
             for (unsigned n = 0; n < 100 && (c.get(0x64) & 0x4) == 0; ++n) {
             }
             c.store(0x88, 0);
           }),
           "");
  CHECK(told([](chip& c) { c.put(0x58 + 0x2000, 1); }).starts_with("a set or XOR alias"));
  CHECK(told([](chip& c) { c.store(0x2088, 0); }).starts_with("a write to the memory"));
  CHECK(told([](chip& c) {
          c.model.hold_in_reset(true);
          (void)c.get(0x50);
        }).starts_with("a read of a register"));
}

// The driver with the portable device and its text, and a host.
struct bench : chip {
  driver usb_block{model.registers(), model.memory()};
  wire_clock clock{cable};
  vtr::usb_device::serial<256> text{
      {.vendor = 0x1209, .product = 0x0001, .maker = "vtr", .name = "a device for tests"}, clock};
  vtr::usb_device::device<driver, vtr::usb_device::serial<256>> device{usb_block, text};
  // The program sleeps until the interrupt line is up; `late` cycles pass before it looks.
  bool sleeps = false;
  std::uint64_t late = 0;
  unsigned met_again = 0; // the host reset the bus and began anew
  hand_host host{cable, [this] {
                   if (sleeps && !model.interrupts())
                     return;
                   if (late != 0)
                     model.compute(late);
                   device.poll();
                 }};

  bool plug_in() {
    usb_block.start();
    device.connect();
    return host.meet();
  }
  ending dtr(bool on) {
    return host
        .control({.request_type = 0x21,
                  .request = 0x22,
                  .value = static_cast<std::uint16_t>(on ? 3 : 0),
                  .index = 0,
                  .length = 0})
        .end;
  }
  std::string read(unsigned ms) {
    std::string got;
    const std::uint64_t end = cable.now() + ms * ticks_per_ms;
    while (cable.now() < end) {
      const outcome one = host.in(2);
      if (one.what == answer::data)
        for (const std::byte b : one.data.view())
          got.push_back(static_cast<char>(b));
      host.idle(50 * ticks_per_us);
    }
    return got;
  }
  // The whole of it: what is wrong, or nothing.
  std::string whole_life() {
    text.add("started\n");
    if (!plug_in() && (++met_again, !host.meet()))
      return "the host gave up; " + wrong();
    if (dtr(true) != ending::done)
      return "DTR was refused; " + wrong();
    std::string got = read(110);
    text.add("a line that is longer than one packet of sixty-four characters, by some\n");
    device.poll(); // whoever adds text has the device look at once
    got += read(5);
    if (got != "started\r\n"
               "a line that is longer than one packet of sixty-four characters, by some\r\n")
      return "read: " + got + "; " + wrong();
    return wrong();
  }
  [[nodiscard]] std::string wrong() const { return joined(host.faults) + joined(model.complaints); }
};

TEST_CASE("rp2350 usb: a host meets it and reads its text") {
  bench b;
  CHECK_EQ(b.whole_life(), "");
  CHECK_EQ(b.model.address(), 5u);
}

TEST_CASE("rp2350 usb: a program that sleeps until the interrupt line is up misses nothing") {
  bench b;
  b.sleeps = true;
  CHECK_EQ(b.whole_life(), "");
  // And the line goes down again, or the processor would never sleep.
  b.host.idle(ticks_per_ms);
  CHECK(!b.model.interrupts());
  CHECK_EQ(b.model.enabled_interrupts() & 0x20000, 0u); // DEV_SOF
}

TEST_CASE("rp2350 usb: a host that sleeps and wakes is seen, and the interrupt line goes down") {
  for (const bool sticks : {false, true}) {
    bench b;
    b.model.suspend_sticks = sticks;
    b.sleeps = true;
    CHECK_EQ(b.whole_life(), "");
    for (unsigned round = 0; round < 3; ++round) {
      b.cable.frames(false);
      b.host.idle(4 * ticks_per_ms);
      // A register that cannot be cleared costs its interrupt. The program then sees the host's
      // sleep when something else wakes it, as a timer does.
      b.device.poll();
      CHECK(b.device.asleep());
      CHECK(!b.model.interrupts());
      b.cable.frames(true);
      b.host.idle(3 * ticks_per_ms);
      CHECK(!b.device.asleep()); // the first frame wakes the program
      CHECK(!b.model.interrupts());
    }
    b.text.add("awake\n");
    b.device.poll();
    CHECK_EQ(b.read(5), "awake\r\n");
    CHECK_EQ(b.wrong(), "");
  }
}

TEST_CASE("rp2350 usb: at each moment of the program, and with each open point of the chip") {
  std::string failed;
  for (unsigned late = 0; late < 200; ++late) {
    bench b;
    b.late = late;
    b.model.read_cycles = 2 + late % 3;
    b.model.flag_ticks = late % 7;
    b.model.control_ticks = late % 4;
    b.model.setup_ticks = late % 5;
    b.model.reset_clears_address = late % 2 != 0;
    b.model.suspend_sticks = late % 4 >= 2;
    b.model.abort_ticks = late % 6;
    b.model.abort_stops_data = late % 8 >= 4;
    if (const std::string wrong = b.whole_life(); !wrong.empty())
      failed += std::to_string(late) + ": " + wrong + "\n";
  }
  CHECK_EQ(failed, "");
}

TEST_CASE("rp2350 usb: each packet lost once, in each way") {
  std::string failed;
  for (const mishap how : {mishap::token_lost, mishap::data_damaged, mishap::handshake_lost})
    for (std::uint64_t at = 0; at < 120; ++at) {
      bench b;
      b.host.spoil_at = at;
      b.host.spoil_with = how;
      const std::string wrong = b.whole_life();
      // A lost ACK of a request's end in the meeting costs a second one, and nothing else does:
      // that of the empty packet after a descriptor, which the chip does not acknowledge twice,
      // and that after SET_ADDRESS, where the host is at the new address and the device is not.
      const bool may =
          how == mishap::handshake_lost && (at == 2 || at == 4 || at == 7 || at == 10 || at == 14);
      if (!wrong.empty() || b.met_again != (may ? 1u : 0u))
        failed += std::to_string(static_cast<int>(how)) + " at " + std::to_string(at) + ": " +
                  std::to_string(b.met_again) + ", " + wrong + "\n";
    }
  CHECK_EQ(failed, "");
}

// A bus whose program is sometimes interrupted after an access, for up to 200 us.
template <class Bus>
struct interrupted_bus {
  template <vtr::regs::word T>
  T read(std::uint32_t offset) noexcept {
    const T value = bus.template read<T>(offset);
    interrupt();
    return value;
  }
  template <vtr::regs::word T>
  void write(std::uint32_t offset, T value) noexcept {
    bus.write(offset, value);
    interrupt();
  }
  void interrupt() noexcept {
    std::uint32_t& dice = *seed;
    dice = dice * 1664525 + 1013904223;
    if (dice != 0 && (dice >> 16) % 300 == 0)
      of->compute((dice >> 8) % 30'000);
  }
  Bus bus;
  usb_device_model* of;
  std::uint32_t* seed;
};

// The program sleeps until the interrupt line is up, and the host goes on by itself, also while
// the program is in the middle of a call. The host's script is a life of the device.
struct own_ways : chip {
  explicit own_ways(std::uint32_t seed) : dice(seed) {}
  std::uint32_t dice;
  using driver_type = vtr::rp2350::usb_controller<interrupted_bus<usb_device_model::register_bus>,
                                                  interrupted_bus<usb_device_model::memory_bus>>;
  driver_type usb_block{{model.registers(), &model, &dice}, {model.memory(), &model, &dice}};
  wire_clock clock{cable};
  vtr::usb_device::serial<256> text{
      {.vendor = 0x1209, .product = 0x0001, .maker = "vtr", .name = "a device for tests"}, clock};
  vtr::usb_device::device<driver_type, vtr::usb_device::serial<256>> device{usb_block, text};
  running_host host{cable};
  std::string failed{}, seen{};

  void expect(bool good, const char* what) {
    if (!good)
      failed += std::string(what) + "; ";
  }
  static constexpr usb::setup_packet set_line{0x21, 0x20, 0, 0, 7}, get_line{0xa1, 0x21, 0, 0, 7},
      dtr_on{0x21, 0x22, 1, 0, 0}, halt{0x02, 3, 0, 0x82, 0}, go_on{0x02, 1, 0, 0x82, 0};

  vtr::task<void> read_text(std::uint64_t ticks) {
    const std::uint64_t end = cable.now() + ticks;
    while (cable.now() < end) {
      const outcome got = co_await host.in(2);
      for (const std::byte b : got.data.view())
        seen.push_back(static_cast<char>(b));
      co_await host.idle(50 * ticks_per_us);
    }
  }
  vtr::task<bool> asks(usb::setup_packet request) {
    const control_result got = co_await host.control(request);
    co_return got.end == ending::done;
  }
  vtr::task<void> life() {
    static constexpr std::array<std::byte, 7> line{
        std::byte{0x11}, std::byte{0x22}, std::byte{0x33}, std::byte{0x44},
        std::byte{0x55}, std::byte{0x66}, std::byte{0x77}};
    static constexpr std::array<std::byte, 64> typed{std::byte{'?'}, std::byte{'?'}};
    for (unsigned round = 0; round < 2; ++round) { // the second finds a device that was in use
      const bool met = co_await host.meet();
      expect(met, "not met");
      if (!met)
        co_return;
      if (round == 0) {
        const control_result set = co_await host.control(set_line, line);
        expect(set.end == ending::done, "SET_LINE_CODING");
      }
      const control_result got = co_await host.control(get_line);
      expect(std::ranges::equal(got.data, line), "GET_LINE_CODING");
      const bool open = co_await asks(dtr_on);
      expect(open, "DTR");
      co_await read_text(103 * ticks_per_ms);
      text.add(round == 0 ? "one\n" : "two\n");
      wakes = true;
      co_await host.idle(2 * ticks_per_ms); // it lies ready
      const bool halted = co_await asks(halt);
      expect(halted, "SET_FEATURE");
      const outcome refused = co_await host.in(2);
      expect(refused.what == answer::stall, "no STALL");
      const bool on = co_await asks(go_on);
      expect(on, "CLEAR_FEATURE");
      host.forget_toggle(0x82);
      for (unsigned n = 0; n < 3; ++n) { // back to back: two events at once for the program
        const answer said = co_await host.out(2, typed);
        expect(said == answer::ack || said == answer::nak, "typed");
        if (n == 0)
          co_await read_text(ticks_per_us);
      }
      co_await read_text(3 * ticks_per_ms);
      text.add("left\n"); // lies in the controller when the bus is reset
      wakes = true;
      co_await host.idle(ticks_per_ms);
    }
    (void)co_await asks(dtr_on);
    co_await read_text(110 * ticks_per_ms);
  }
  bool wakes = false; // the program has something to say

  std::string run() {
    usb_block.start();
    device.connect();
    host.begin(life());
    const std::uint64_t end = cable.now() + 1'000 * ticks_per_ms;
    while (!host.ended() && cable.now() < end) {
      if (model.interrupts() || std::exchange(wakes, false))
        device.poll();
      model.compute(50);
    }
    expect(host.ended(), "the host waits for ever");
    expect(seen == "one\r\nleft\r\ntwo\r\nleft\r\n", seen.c_str());
    // Endpoint 1 IN is an interrupt endpoint, 2 a bulk one: bits 27:26 (table 1304).
    expect((model.peek_memory(0x08) >> 26 & 3) == 3, "the type of endpoint 1");
    expect((model.peek_memory(0x10) >> 26 & 3) == 2, "the type of endpoint 2");
    return failed + joined(host.faults) + joined(model.complaints);
  }
};

TEST_CASE("rp2350 usb: two meetings and all between, with a host that waits for no call") {
  std::string failed;
  for (std::uint32_t seed = 0; seed < 60; ++seed) { // 0: nothing interrupts the program
    own_ways b(seed * 0x9e3779b9u);
    b.model.flag_ticks = seed % 7;
    b.model.control_ticks = seed % 4;
    b.model.reset_clears_address = seed % 2 != 0;
    if (const std::string wrong = b.run(); !wrong.empty())
      failed += std::to_string(seed) + ": " + wrong + "\n";
  }
  CHECK_EQ(failed, "");
}

// The driver alone, after a bus reset.
struct bare : chip {
  driver usb_block{model.registers(), model.memory()};
  bare() {
    usb_block.start();
    usb_block.connect(true);
    cable.reset(true);
    cable.pass(ticks_per_ms);
    cable.reset(false);
    cable.pass(ticks_per_us);
    (void)next();
  }
  event next() { return usb_block.next_event(); }
  void send(std::uint8_t endpoint, std::string_view text) {
    usb_block.send(endpoint, std::as_bytes(std::span(text)));
  }
};

TEST_CASE("rp2350 usb: what lay ready for one request is not the answer to the next") {
  // The second setup packet comes before the first answer was fetched. The host's IN token then
  // comes at each moment around the program's look at it.
  std::string failed;
  unsigned taken_back = 0, doubted = 0;
  for (std::uint64_t cycles = 0; cycles < 1'200; ++cycles) {
    bare b;
    (void)b.run(token::setup, 0, asks_for_18);
    CHECK(b.next().what == happened::setup);
    b.send(0x80, "old");
    (void)b.run(token::setup, 0, asks_for_9);
    b.begin(token::in, 0);
    b.model.compute(cycles);
    const event second = b.next();
    b.finish();
    const bool went = b.cable.last().what == answer::data;
    if (second.what != happened::setup || second.setup.length != 9 || second.doubtful != went ||
        !b.model.complaints.empty())
      failed += std::to_string(cycles) + " ";
    ++(went ? doubted : taken_back);
    if (b.next().what != happened::none)
      failed += std::to_string(cycles) + " (an old event) ";
    b.send(0x80, "new");
    if (const outcome got = b.run(token::in, 0);
        got.what != answer::data || !got.data.data1 || got.data.bytes[0] != std::byte{'n'})
      failed += std::to_string(cycles) + " (the new answer) ";
  }
  CHECK_EQ(failed, "");
  CHECK(taken_back > 100);
  CHECK(doubted > 100);
}

TEST_CASE("rp2350 usb: the empty end of a request that lay ready casts doubt on the next") {
  // The host takes it for the whole answer to its new question. Seen while it goes; once it has
  // gone, nobody can tell which request it ended.
  std::string failed;
  unsigned doubted = 0;
  for (std::uint64_t cycles = 0; cycles < 1'200; ++cycles) {
    bare b;
    (void)b.run(token::setup, 0, gives_address);
    (void)b.next();
    b.send(0x80, {});
    (void)b.run(token::setup, 0, asks_for_9);
    b.begin(token::in, 0);
    b.model.compute(cycles);
    const event second = b.next();
    b.finish();
    const bool went = b.cable.last().what == answer::data;
    if (second.what != happened::setup || (second.doubtful && !went))
      failed += std::to_string(cycles) + " ";
    doubted += second.doubtful ? 1 : 0;
  }
  CHECK_EQ(failed, "");
  CHECK(doubted > 100);
}

TEST_CASE("rp2350 usb: requests that ended as they should cast no doubt on the next") {
  bare b;
  (void)b.run(token::setup, 0, asks_for_18);
  (void)b.next();
  b.usb_block.receive(0);
  b.send(0x80, "answer");
  CHECK(b.run(token::in, 0).what == answer::data);
  CHECK(b.run(token::out, 0, {}, true).what == answer::ack);
  (void)b.run(token::setup, 0, gives_address); // all before the program looks
  const event second = b.next();
  CHECK(second.what == happened::setup);
  CHECK(!second.doubtful);
  CHECK(b.next().what == happened::none);

  b.send(0x80, {}); // the end of a request without data
  CHECK(b.run(token::in, 0).what == answer::data);
  (void)b.run(token::setup, 0, asks_for_9);
  const event third = b.next();
  CHECK(third.what == happened::setup);
  CHECK(!third.doubtful);
}

TEST_CASE("rp2350 usb: data that came where the end of the request before belonged are doubted") {
  bare b;
  (void)b.run(token::setup, 0, asks_for_18);
  (void)b.next();
  b.usb_block.receive(0); // for the empty packet, which never comes
  (void)b.run(token::setup, 0, gives_7);
  CHECK(b.run(token::out, 0, "1234567", true).what == answer::ack);
  const event second = b.next();
  CHECK(second.what == happened::setup);
  CHECK(second.doubtful);
  CHECK(b.next().what == happened::none);
}

TEST_CASE("rp2350 usb: an answer to a request that was overtaken does nothing to the new one") {
  bare b;
  (void)b.run(token::setup, 0, asks_for_18);
  (void)b.next();
  (void)b.run(token::setup, 0, asks_for_9); // and the program answers the first
  b.usb_block.stall(0x80);
  b.usb_block.stall(0x00);
  b.usb_block.receive(0x00);
  b.send(0x80, "old");
  CHECK(b.run(token::in, 0).what == answer::nak);
  CHECK(b.next().setup.length == 9);
  b.send(0x80, "new");
  const outcome got = b.run(token::in, 0);
  CHECK(got.what == answer::data);
  CHECK(got.data.bytes[0] == std::byte{'n'});
  CHECK_EQ(joined(b.model.complaints), "");
}

TEST_CASE("rp2350 usb: a call for one request never hits the next, at each moment of its arrival") {
  // The second setup packet is on the wire, for some 1,725 cycles, while the program answers the
  // first. Then the host asks for the answer to the second, before the program looks.
  std::uint64_t takes = 0; // until SETUP_REC is there, in the wire's ticks
  {
    bare one;
    one.model.setup_ticks = 0;
    const std::uint64_t begun = one.cable.now();
    one.begin(token::setup, 0, asks_for_9);
    while (one.cable.busy() && (one.get(0x50) & 0x20000) == 0)
      one.cable.pass(1);
    takes = one.cable.now() - begun;
  }
  unsigned in_time = 0;
  std::string failed;
  for (const unsigned setup_ticks : {0u, 1u, 4u})
    for (const bool refuses : {true, false})
      for (std::uint64_t cycles = 1'500; cycles < 1'900; ++cycles) {
        bare b;
        b.model.setup_ticks = setup_ticks;
        (void)b.run(token::setup, 0, asks_for_18);
        (void)b.next();
        const std::uint64_t begun = b.cable.now();
        b.begin(token::setup, 0, asks_for_9);
        b.model.compute(cycles);
        if (refuses) {
          b.usb_block.stall(0x80);
          b.usb_block.stall(0x00);
        } else {
          b.usb_block.receive(0x00);
          b.send(0x80, "old");
        }
        const bool came = b.cable.now() > begun + takes + setup_ticks + 2;
        b.finish();
        const answer said = b.run(token::in, 0).what;
        const event second = b.next();
        // What was ready before the packet came can go to the wrong request, and is doubted then.
        const bool good =
            said == answer::nak || (!refuses && !came && said == answer::data && second.doubtful);
        in_time += came && cycles * 48 < takes * 150 ? 1 : 0;
        if (!good || second.what != happened::setup || second.setup.length != 9 ||
            !b.model.complaints.empty())
          failed += std::to_string(setup_ticks) + (refuses ? " stall " : " send ") +
                    std::to_string(cycles) + "; ";
      }
  CHECK_EQ(failed, "");
  CHECK(in_time > 50); // the packet came during the calls
}

TEST_CASE("rp2350 usb: a late call for one request does nothing while the host asks for the next") {
  std::string failed;
  for (const bool refuses : {true, false})
    for (std::uint64_t cycles = 0; cycles < 700; ++cycles) {
      bare b;
      (void)b.run(token::setup, 0, asks_for_18);
      (void)b.next();
      (void)b.run(token::setup, 0, asks_for_9);
      b.begin(token::in, 0);
      b.model.compute(cycles);
      if (refuses)
        b.usb_block.stall(0x80);
      else
        b.send(0x80, "old");
      b.finish();
      if (b.cable.last().what != answer::nak || !b.model.complaints.empty())
        failed += (refuses ? " stall " : " send ") + std::to_string(cycles);
    }
  CHECK_EQ(failed, "");
}

TEST_CASE("rp2350 usb: a packet that the host had before a bus reset is told before the reset") {
  bare b;
  b.usb_block.open(0x82, usb::transfer_type::bulk);
  b.send(0x82, "text");
  CHECK(b.run(token::in, 2).what == answer::data);
  b.cable.reset(true);
  b.cable.pass(ticks_per_ms);
  b.cable.reset(false);
  const event first = b.next();
  CHECK(first.what == happened::sent);
  CHECK(first.endpoint == 0x82);
  CHECK(b.next().what == happened::reset);
  CHECK(b.next().what == happened::none);
}

TEST_CASE("rp2350 usb: two packets that ended before the program looked are told one by one") {
  bare b;
  b.usb_block.open(0x82, usb::transfer_type::bulk);
  b.usb_block.open(0x02, usb::transfer_type::bulk);
  b.usb_block.receive(0x02);
  b.send(0x82, "text");
  CHECK(b.run(token::in, 2).what == answer::data);
  CHECK(b.run(token::out, 2, "typed").what == answer::ack);
  const event first = b.next();
  CHECK(first.what == happened::sent);
  CHECK(first.endpoint == 0x82);
  const event second = b.next();
  CHECK(second.what == happened::received);
  CHECK(second.endpoint == 0x02);
  CHECK_EQ(+second.size, 5);
  CHECK(b.next().what == happened::none);
}

TEST_CASE("rp2350 usb: a bus reset wakes the program by itself") {
  bare b;
  CHECK(b.next().what == happened::none);
  CHECK(!b.model.interrupts());
  b.cable.reset(true);
  b.cable.pass(ticks_per_ms); // the bus counts as asleep only after 3
  CHECK(b.model.interrupts());
  CHECK(b.next().what == happened::reset);
}

TEST_CASE("rp2350 usb: an endpoint's packet is told before the setup packet that came after it") {
  bare b;
  b.usb_block.open(0x82, usb::transfer_type::bulk);
  b.send(0x82, "text");
  CHECK(b.run(token::in, 2).what == answer::data);
  (void)b.run(token::setup, 0, asks_for_18);
  const event first = b.next();
  CHECK(first.what == happened::sent);
  CHECK(first.endpoint == 0x82);
  CHECK(b.next().what == happened::setup);
}

TEST_CASE("rp2350 usb: the new address holds within 2 ms of the status packet") {
  bare b;
  (void)b.run(token::setup, 0, gives_address);
  CHECK(b.next().setup.value == 5);
  b.usb_block.set_address(5);
  b.begin(token::in, 0);
  b.send(0x80, {}); // and the program does nothing for a long time after it
  CHECK(!b.cable.busy());
  CHECK_EQ(b.model.address(), 5u);
  CHECK(b.next().what == happened::sent);

  // A host that comes later: send() has a bound, and the event brings the address.
  bare c;
  (void)c.run(token::setup, 0, gives_address);
  (void)c.next();
  c.usb_block.set_address(5);
  const std::uint64_t before = c.cable.now();
  c.send(0x80, {});
  CHECK(c.cable.now() - before < 3 * ticks_per_ms / 2);
  CHECK_EQ(c.model.address(), 0u);
  CHECK(c.run(token::in, 0).what == answer::data);
  CHECK(c.next().what == happened::sent);
  CHECK_EQ(c.model.address(), 5u);
}

TEST_CASE("rp2350 usb: a halt at each moment of a packet begins with DATA0 again") {
  std::string failed;
  for (std::uint64_t cycles = 0; cycles < 1'200; ++cycles) {
    bare b;
    b.usb_block.open(0x82, usb::transfer_type::bulk);
    b.send(0x82, "one");
    CHECK(b.run(token::in, 2).what == answer::data);
    (void)b.next();
    b.send(0x82, "two"); // DATA1
    b.begin(token::in, 2);
    b.model.compute(cycles);
    b.usb_block.stall(0x82);
    b.finish();
    const bool went = b.cable.last().what == answer::data;
    if (b.run(token::in, 2).what != answer::stall)
      failed += std::to_string(cycles) + " (no stall) ";
    b.usb_block.unstall(0x82);
    if ((b.next().what == happened::sent) != went)
      failed += std::to_string(cycles) + " (sent) ";
    if (went)
      b.send(0x82, "three");
    const outcome got = b.run(token::in, 2);
    if (got.what != answer::data || got.data.data1 ||
        got.data.bytes[1] != (went ? std::byte{'h'} : std::byte{'w'}) ||
        !b.model.complaints.empty())
      failed += std::to_string(cycles) + " ";
  }
  CHECK_EQ(failed, "");
}

TEST_CASE("rp2350 usb: the end of a halt that never was, at each moment of a packet") {
  // Hosts send CLEAR_FEATURE(ENDPOINT_HALT) to begin with DATA0, halt or not.
  std::string failed;
  for (std::uint64_t cycles = 0; cycles < 1'200; ++cycles) {
    bare b;
    b.usb_block.open(0x82, usb::transfer_type::bulk);
    b.send(0x82, "one");
    CHECK(b.run(token::in, 2).what == answer::data);
    (void)b.next();
    b.send(0x82, "two"); // DATA1
    b.begin(token::in, 2);
    b.model.compute(cycles);
    b.usb_block.unstall(0x82);
    b.finish();
    // It went before the end of the halt as DATA1, after it as DATA0, or not yet.
    const outcome first = b.cable.last();
    if (first.what == answer::data) {
      if (b.next().what != happened::sent)
        failed += std::to_string(cycles) + " (sent) ";
      b.send(0x82, "three");
    }
    const bool expected = first.what == answer::data && !first.data.data1;
    const outcome got = b.run(token::in, 2);
    if (got.what != answer::data || got.data.data1 != expected || !b.model.complaints.empty())
      failed += std::to_string(cycles) + " ";
  }
  CHECK_EQ(failed, "");
}

TEST_CASE("rp2350 usb: a packet is taken back, or was sent, at each moment and never both") {
  std::string failed;
  for (std::uint64_t cycles = 0; cycles < 1'200; ++cycles) {
    bare b;
    b.usb_block.open(0x82, usb::transfer_type::bulk);
    b.send(0x82, "one");
    b.begin(token::in, 2);
    b.model.compute(cycles);
    const bool back = b.usb_block.revoke(0x82);
    b.finish();
    const bool went = b.cable.last().what == answer::data;
    if (back == went || (b.next().what == happened::sent) != went)
      failed += std::to_string(cycles) + " ";
    b.send(0x82, "two");
    if (const outcome got = b.run(token::in, 2);
        got.what != answer::data || got.data.data1 != went || !b.model.complaints.empty())
      failed += std::to_string(cycles) + " (the next) ";
  }
  CHECK_EQ(failed, "");
}

TEST_CASE("rp2350 usb: a packet's length and the next buffer wait for the chip's last write") {
  // The flag comes before the buffer's control is written back (12.7.3.8.2, steps 3 and 4).
  std::string failed;
  for (unsigned ticks = 0; ticks <= 3; ++ticks)
    for (std::uint64_t cycles = 0; cycles < 40; ++cycles) {
      bare b;
      b.model.control_ticks = ticks;
      b.usb_block.open(0x02, usb::transfer_type::bulk);
      for (const std::string_view typed : {"abc", "defgh"}) {
        b.usb_block.receive(0x02);
        b.begin(token::out, 2, typed, typed.size() == 5);
        b.model.compute(cycles); // the program looks at another moment of the flag each time
        event got = b.next();
        for (unsigned n = 0; n < 1'000 && got.what == happened::none; ++n)
          got = b.next();
        b.finish();
        if (got.what != happened::received || got.size != typed.size())
          failed += std::to_string(ticks) + "/" + std::to_string(cycles) + " ";
      }
      failed += joined(b.model.complaints);
    }
  CHECK_EQ(failed, "");
}

TEST_CASE("rp2350 usb: the end of an abort that was given up is not taken for the next one's") {
  std::string failed;
  for (std::uint64_t cycles = 0; cycles < 1'200; cycles += 7) {
    bare b;
    b.model.abort_done_stays = true;
    b.model.abort_ticks = 2 * ticks_per_ms;
    b.usb_block.open(0x82, usb::transfer_type::bulk);
    b.send(0x82, "one");
    (void)b.usb_block.revoke(0x82);
    b.cable.pass(2 * ticks_per_ms);
    b.model.abort_ticks = 2;
    b.model.complaints.clear(); // a buffer under a controller that does not let go
    b.send(0x82, "two");
    b.begin(token::in, 2);
    b.model.compute(cycles);
    const bool back = b.usb_block.revoke(0x82);
    b.finish();
    if (back == (b.cable.last().what == answer::data) || !b.model.complaints.empty())
      failed += std::to_string(cycles) + " ";
  }
  CHECK_EQ(failed, "");
}

TEST_CASE("rp2350 usb: a device that left the cable tells of no request from before") {
  bare b;
  (void)b.run(token::setup, 0, asks_for_18);
  b.usb_block.connect(false);
  CHECK(b.next().what == happened::none);
}

TEST_CASE("rp2350 usb: an abort that never ends holds the program for a bounded time") {
  bare b;
  b.model.abort_never_ends = true;
  b.usb_block.open(0x82, usb::transfer_type::bulk);
  b.send(0x82, "one");
  const std::uint64_t before = b.cable.now();
  (void)b.usb_block.revoke(0x82);
  CHECK(b.cable.now() - before < 3 * ticks_per_ms / 2);
}

} // namespace
