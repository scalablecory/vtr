// The BCM2835-family drivers against their register models (testing/models.hpp). Each
// test also checks the model recorded no fault: the driver touched only registers the
// block has, at their width, with the access they allow.
#include <array>
#include <cstring>
#include <functional>
#include <optional>
#include <utility>
#include <vtr/bcm2835/testing/models.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::bcm2835;
namespace m = vtr::bcm2835::testing;

// --- interrupt controllers -----------------------------------------------------------------

TEST_CASE("bcm2835 armctrl: init disables every line; enabled raised lines are pending") {
  m::armctrl_model hw;
  hw.enabled[0] = 0xff;
  hw.enabled[1] = hw.enabled[2] = 0xffffffffu;
  armctrl<m::bus> ic(hw.s.bus());
  ic.init();
  CHECK_EQ(hw.enabled[0], 0u);
  CHECK_EQ(hw.enabled[1], 0u);
  CHECK_EQ(hw.enabled[2], 0u);
  hw.raw[1] = 1u << 1;  // system timer channel 1, GPU 1
  hw.raw[2] = 1u << 25; // PL011, GPU 57
  CHECK(!ic.next_pending());
  REQUIRE(ic.enable(line(2, 25)));
  CHECK(ic.next_pending() == line(2, 25));
  REQUIRE(ic.enable(line(1, 1)));
  CHECK(ic.next_pending() == line(1, 1)); // bank 1 before bank 2
  hw.raw[0] = 1u << 1;                    // the mailbox, ARM basic 1
  REQUIRE(ic.enable(line(0, 1)));
  CHECK(ic.next_pending() == line(0, 1));
  REQUIRE(ic.disable(line(0, 1)));
  REQUIRE(ic.disable(line(1, 1)));
  CHECK(ic.next_pending() == line(2, 25));
  CHECK_EQ(hw.enabled[2], 1u << 25); // enabling one line left the others alone
  // Bank 1 alone: found through basic bit 8, not bit 9.
  REQUIRE(ic.disable(line(2, 25)));
  REQUIRE(ic.enable(line(1, 1)));
  CHECK(ic.next_pending() == line(1, 1));
  CHECK_EQ(hw.s.faults(), 0u);
}

// P13B-8: a GPU interrupt basic_pending shows only as a shortcut (bits 10-20) is still
// found: the PL011 (57), USB (9), EMMC (62); others through bits 8 and 9 as before.
TEST_CASE("bcm2835 armctrl: shortcut interrupts are found without the bank bits") {
  m::armctrl_model hw;
  hw.shortcuts = true;
  armctrl<m::bus> ic(hw.s.bus());
  ic.init();
  hw.raw[1] = (1u << 9) | (1u << 1);   // USB (GPU 9, a shortcut), system timer 1 (not)
  hw.raw[2] = (1u << 25) | (1u << 30); // PL011 (57) and EMMC (62)
  for (unsigned l : {line(1, 9), line(1, 1), line(2, 25), line(2, 30)})
    REQUIRE(ic.enable(l));
  unsigned found[4] = {};
  for (unsigned& f : found) {
    const auto l = ic.next_pending();
    REQUIRE(l);
    f = *l;
    REQUIRE(ic.disable(*l)); // as the board's handler does
  }
  CHECK(!ic.next_pending());
  CHECK_EQ(found[0], line(1, 9)); // the shortcuts in their bit order
  CHECK_EQ(found[1], line(2, 25));
  CHECK_EQ(found[2], line(2, 30));
  CHECK_EQ(found[3], line(1, 1)); // through bit 8
  CHECK_EQ(hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 armctrl: lines outside the controller are refused") {
  m::armctrl_model hw;
  armctrl<m::bus> ic(hw.s.bus());
  CHECK(!ic.enable(8)); // basic bank has eight lines
  CHECK(!ic.enable(31));
  CHECK(!ic.enable(96));
  CHECK(!ic.disable(1000));
  CHECK_EQ(hw.s.writes(), 0u);
}

TEST_CASE("bcm2836 local intc: the virtual timer and the GPU line reach their cores") {
  m::local_model hw;
  local_intc<m::bus> lc(hw.s.bus());
  lc.init(1);
  CHECK_EQ(hw.gpu_core, 1u);
  hw.timers_raised[0] = 1u << local_line::timer_virtual;
  CHECK_EQ(lc.source(0), 0u); // not enabled
  REQUIRE(lc.timer_irq(0, local_line::timer_virtual, true));
  CHECK_EQ(lc.source(0), 1u << local_line::timer_virtual);
  REQUIRE(lc.timer_irq(0, local_line::timer_physical, true));
  CHECK_EQ(hw.timer_ctl[0], (1u << 3) | (1u << 1)); // read-modify-write kept the first
  REQUIRE(lc.timer_irq(0, local_line::timer_virtual, false));
  CHECK_EQ(lc.source(0), 0u);
  hw.gpu_raised = true;
  CHECK_EQ(lc.source(1), 1u << local_line::gpu);
  CHECK_EQ(lc.source(0), 0u);
  CHECK(!lc.timer_irq(4, 0, true));
  CHECK(!lc.timer_irq(0, 4, true));
  CHECK_EQ(lc.source(7), 0u);
  CHECK_EQ(hw.s.faults(), 0u);
}

TEST_CASE("bcm2836 local intc: mailboxes set, raise, read and clear") {
  m::local_model hw;
  local_intc<m::bus> lc(hw.s.bus());
  lc.init(0);
  REQUIRE(lc.mailbox_irq(2, 3, true));
  lc.send(2, 3, 0x5);
  lc.send(2, 3, 0x2);
  CHECK_EQ(lc.mailbox(2, 3), 0x7u);
  CHECK_EQ(lc.source(2), 1u << (local_line::mailbox0 + 3));
  lc.clear(2, 3, 0x5);
  CHECK_EQ(lc.mailbox(2, 3), 0x2u);
  lc.clear(2, 3, 0x2);
  CHECK_EQ(lc.source(2), 0u);
  lc.send(4, 0, 1); // no such core: nothing written
  CHECK_EQ(lc.mailbox(4, 0), 0u);
  CHECK_EQ(hw.s.faults(), 0u);
}

// --- system timer ----------------------------------------------------------------------------

TEST_CASE("bcm2835 system timer: the 64-bit count survives a carry between its halves") {
  m::timer_model hw;
  system_timer<m::bus> t(hw.s.bus());
  hw.counter = 0x00000001fffffffeull;
  CHECK_EQ(t.count(), 0x00000001fffffffeull);
  // The low word wraps between the reads of CHI and CLO: the first pair would be
  // 0x1'00000002 read as 0x1'xxxxxxxx with the old high word.
  hw.counter = 0x00000001ffffffffull;
  hw.advance_per_read = 3;
  // CHI 1, CLO 0xffffffff, CHI 2 (changed): read again, CLO 2, CHI 2.
  CHECK_EQ(t.count(), 0x0000000200000002ull);
  hw.advance_per_read = 0;
  hw.counter = 5'000'000;
  CHECK_EQ(t.now().ns, 5'000'000'000ll);
  CHECK_EQ(hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 system timer: an armed ARM channel matches and is acknowledged") {
  m::timer_model hw;
  system_timer<m::bus> t(hw.s.bus());
  using c = system_timer<m::bus>::compare;
  hw.counter = 1000;
  REQUIRE(t.arm_after(1, 250) == c::armed);
  CHECK_EQ(hw.compare[1], 1250u);
  hw.tick(249);
  CHECK(!t.matched(1));
  hw.tick(1);
  CHECK(t.matched(1));
  t.clear(1);
  CHECK(!t.matched(1));
  // Re-arming clears a stale match first.
  hw.matched |= 1u << 3;
  REQUIRE(t.arm(3, 5000) == c::armed);
  CHECK(!t.matched(3));
  // The VideoCore's channels are refused.
  CHECK(t.arm(0, 1) == c::refused);
  CHECK(t.arm(2, 1) == c::refused);
  CHECK_EQ(hw.compare[0], 0u);
  CHECK_EQ(hw.s.faults(), 0u);
}

// P13B-10: the channel matches on equality only, so a compare the counter has already
// passed would fire after the 32-bit wrap; arm reports it instead.
TEST_CASE("bcm2835 system timer: a compare the counter already passed is reported") {
  m::timer_model hw;
  system_timer<m::bus> t(hw.s.bus());
  using c = system_timer<m::bus>::compare;
  hw.counter = 0xffff'fff0ull;
  CHECK(t.arm(1, 0xffff'ff00u) == c::passed); // behind the counter
  CHECK(t.arm(1, 0xffff'fff0u) == c::passed); // the counter is there already
  CHECK(t.arm(1, 0x10u) == c::armed);         // ahead, across the wrap
  // Time passes between reading the counter and writing the compare (an interrupt):
  // the 5 us asked for are gone by the time it lands.
  hw.counter = 5000;
  hw.advance_per_read = 8;
  CHECK(t.arm_after(3, 5) == c::passed);
  hw.advance_per_read = 0;
  hw.tick(1000);
  CHECK(!t.matched(3)); // indeed no match would come
  CHECK_EQ(hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 system timer: the clock wrapper is a time::clock") {
  m::timer_model hw;
  static_assert(time::clock<system_clock<m::bus>>);
  system_clock<m::bus> c{hw.s.bus()};
  hw.counter = 42;
  CHECK_EQ(c.now().ns, 42'000ll);
}

// --- mini UART -------------------------------------------------------------------------------

TEST_CASE("bcm2835 aux uart: divisor from the core clock, rounded, in range") {
  CHECK(mini_uart_divisor(250'000'000, 115200) == 270u); // 250 MHz / (8 * 271) = 115313
  CHECK(mini_uart_divisor(500'000'000, 115200) == 542u);
  CHECK(!mini_uart_divisor(250'000'000, 0));
  CHECK(!mini_uart_divisor(250'000'000, 50'000'000)); // above clock / 8
  CHECK(!mini_uart_divisor(250'000'000, 100));        // divisor past 16 bits
  CHECK(mini_uart_divisor(8 * 115200, 115200) == 0u); // the fastest rate: divisor 0
}

TEST_CASE("bcm2835 aux uart: init enables it in AUX, keeps the SPIs, and sends") {
  m::aux_model hw;
  hw.aux.poke(aux_regs::enables::offset, 0x6); // both SPIs on
  hw.received = {'s', 't', 'a', 'l', 'e'};     // what an earlier stage left in the FIFOs
  hw.drains = false;
  hw.fifo_room = 3;
  aux_uart<m::bus, m::bus> u(hw.aux.bus(), hw.mu.bus());
  REQUIRE(u.init(250'000'000, 115200));
  CHECK(hw.received.empty()); // both FIFOs cleared
  CHECK_EQ(hw.fifo_room, 8u);
  hw.drains = true;
  CHECK_EQ(hw.aux.peek(aux_regs::enables::offset), 0x7u);
  CHECK_EQ(hw.mu.peek(mu_regs::baud::offset), 270u);
  CHECK_EQ(hw.mu.peek(mu_regs::lcr::offset), 3u);
  CHECK_EQ(hw.mu.peek(mu_regs::cntl::offset), 3u);
  for (char c : std::string_view("hi\n"))
    CHECK(u.put(c));
  CHECK_EQ(hw.sent, std::string("hi\n"));
  hw.received = {'o', 'k'};
  CHECK_EQ(u.get(), 'o');
  CHECK_EQ(u.get(), 'k');
  CHECK_EQ(u.get(), -1);
  CHECK_EQ(hw.aux.faults() + hw.mu.faults(), 0u);
}

TEST_CASE("bcm2835 aux uart: a bad rate leaves it disabled") {
  m::aux_model hw;
  aux_uart<m::bus, m::bus> u(hw.aux.bus(), hw.mu.bus());
  CHECK(!u.init(250'000'000, 0));
  CHECK(!hw.enabled());
  CHECK_EQ(hw.mu.writes(), 0u);
}

TEST_CASE("bcm2835 aux uart: a bad rate turns off what an earlier stage left on") {
  m::aux_model hw;
  aux_uart<m::bus, m::bus> u(hw.aux.bus(), hw.mu.bus());
  hw.aux.poke(aux_regs::enables::offset, 0x7); // the mini UART and both SPIs
  REQUIRE(hw.enabled());
  CHECK(!u.init(250'000'000, 0));
  CHECK(!hw.enabled());
  CHECK_EQ(hw.aux.peek(aux_regs::enables::offset), 0x6u); // the SPIs kept
}

TEST_CASE("bcm2835 aux uart: a FIFO that never drains drops and counts, bounded") {
  m::aux_model hw;
  hw.drains = false;
  aux_uart<m::bus, m::bus> u(hw.aux.bus(), hw.mu.bus());
  REQUIRE(u.init(250'000'000, 115200));
  for (int i = 0; i < 8; ++i)
    CHECK(u.put('x'));
  const auto reads = hw.mu.reads();
  CHECK(!u.put('y'));
  CHECK_EQ(u.dropped(), 1u);
  CHECK(hw.mu.reads() - reads <= aux_uart_max_polls + 1);
  CHECK_EQ(hw.sent.size(), 8u);
}

TEST_CASE("bcm2835 aux uart: a receive overrun is counted once, whoever reads the status") {
  m::aux_model hw;
  aux_uart<m::bus, m::bus> u(hw.aux.bus(), hw.mu.bus());
  REQUIRE(u.init(250'000'000, 115200));
  for (int i = 0; i < 8; ++i)
    hw.arrives('a');
  CHECK_EQ(u.get(), 'a');
  CHECK_EQ(u.overruns(), 0u); // full, and nothing lost
  hw.arrives('b');
  hw.arrives('c');
  hw.arrives('d');   // two lost before anybody looks: one overrun
  CHECK(u.put('x')); // the writer's look at the status clears the bit
  CHECK_EQ(u.overruns(), 1u);
  for (int i = 0; i < 8; ++i)
    CHECK(u.get() >= 0);
  CHECK_EQ(u.get(), -1);
  CHECK_EQ(u.overruns(), 1u);
  for (int i = 0; i < 9; ++i)
    hw.arrives('e');
  CHECK_EQ(u.get(), 'e');
  CHECK_EQ(u.overruns(), 2u);
  CHECK_EQ(u.dropped(), 0u);
  CHECK_EQ(hw.aux.faults() + hw.mu.faults(), 0u);
}

// --- mailbox and property channel -----------------------------------------------------------

namespace {
struct fw_rig {
  alignas(64) std::array<std::uint8_t, 1024> ram{};
  m::mailbox_model hw;
  std::span<std::uint32_t> buffer;
  fw_rig() {
    hw.ram = ram.data();
    hw.ram_bus = 0xc0001000; // phys 0x1000 through the 0xc0000000 alias
    hw.ram_size = ram.size();
    m::test_memory::base = ram.data();
    m::test_memory::phys_base = 0x1000;
    m::test_memory::cleans = m::test_memory::invalidates = 0;
    buffer = {reinterpret_cast<std::uint32_t*>(ram.data()), 64};
  }
  firmware<m::bus, m::test_memory> fw() { return {hw.s.bus(), buffer, 0xc0000000}; }
};
// The looks at a status that a call without a clock takes at most.
constexpr unsigned mailbox_looks = mailbox_wait.ns / poll_clock::step.ns;

// The time a test gives the driver: each reading is `step` later than the last, and at
// `due` one thing happens in the model.
struct timeline {
  time::instant now{};
  time::duration step = time::milliseconds(1);
  time::instant due{};
  std::function<void()> event;
};
struct test_clock {
  timeline* times;
  time::instant now() noexcept {
    times->now += times->step;
    if (times->event && times->now >= times->due)
      std::exchange(times->event, nullptr)();
    return times->now;
  }
};
struct timed_rig : fw_rig {
  timeline times;
  firmware<m::bus, m::test_memory, test_clock> dev{hw.s.bus(), buffer, 0xc0000000,
                                                   test_clock{&times}};
  void at(std::int64_t ms, std::function<void()> f) {
    times.due = times.now + time::milliseconds(ms);
    times.event = std::move(f);
  }
  void late_answer() { hw.to_arm.push_back(hw.last); }
  // One request: how it ended (nothing: answered), and the milliseconds it took.
  struct outcome {
    std::optional<mailbox_error> error;
    std::int64_t ms;
  };
  outcome ask() {
    const auto start = times.now;
    const auto r = dev.board_revision();
    const auto ms = (times.now - start).ns / 1'000'000;
    if (r)
      return {{}, ms};
    CHECK(r.error().what == firmware_error::kind::mailbox);
    return {static_cast<mailbox_error>(r.error().code), ms};
  }
};
// The bound of 1 s, and the few looks that find it passed.
bool one_second(std::int64_t ms) { return ms >= 1000 && ms <= 1005; }
} // namespace

TEST_CASE("bcm2835 firmware: a request without an answer ends after 1 s of the clock") {
  timed_rig r;
  r.hw.answer = false;
  const auto silent = r.ask();
  CHECK(silent.error == mailbox_error::no_answer);
  CHECK(one_second(silent.ms));
  const auto next = r.ask(); // the late answer never comes: nothing is sent
  CHECK(next.error == mailbox_error::abandoned);
  CHECK(one_second(next.ms));
  CHECK_EQ(r.hw.calls, 1u);
}

TEST_CASE("bcm2835 firmware: the clock decides when a request ends, not the number of looks") {
  timed_rig r;
  r.hw.answer = false;
  r.times.step = time::milliseconds(100);
  const auto reads = r.hw.s.reads();
  CHECK(r.ask().error == mailbox_error::no_answer);
  CHECK(r.ask().error == mailbox_error::abandoned);
  CHECK(r.hw.s.reads() - reads <= 26);
}

TEST_CASE("bcm2835 firmware: a late answer is waited for once; then each request looks for it") {
  timed_rig r;
  r.hw.answer = false;
  CHECK(r.ask().error == mailbox_error::no_answer);
  CHECK(r.ask().error == mailbox_error::abandoned); // this one waited
  for (int i = 0; i < 3; ++i) {
    const auto next = r.ask();
    CHECK(next.error == mailbox_error::abandoned);
    CHECK(next.ms <= 5);
  }
  CHECK_EQ(r.hw.calls, 1u);
  // The answer comes, behind two messages of nobody's: the next request is sent.
  r.hw.to_arm = {0xc0002008, 0xc0003008};
  r.late_answer();
  const auto sent = r.ask();
  CHECK(sent.error == mailbox_error::no_answer);
  CHECK_EQ(r.hw.calls, 2u);
  // The wait is for each lost answer: this one is waited for again.
  const auto waited = r.ask();
  CHECK(waited.error == mailbox_error::abandoned);
  CHECK(one_second(waited.ms));
  // A mailbox that never says it is empty does not hold the look for ever.
  r.hw.never_empty = true;
  const auto noise = r.ask();
  CHECK(noise.error == mailbox_error::abandoned);
  CHECK(noise.ms <= 1005);
  CHECK_EQ(r.hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 firmware: a second object with its own buffer asks while an answer is lost") {
  fw_rig r;
  auto lost = r.fw();
  r.hw.answer = false;
  CHECK(lost.board_revision().error() == firmware_error::of(mailbox_error::no_answer));
  r.hw.answer = true;
  const std::span<std::uint32_t> own{reinterpret_cast<std::uint32_t*>(r.ram.data() + 512), 64};
  firmware<m::bus, m::test_memory> again{r.hw.s.bus(), own, 0xc0000000};
  r.hw.foreign_before = {0xc0001008}; // the lost answer comes while the second one waits
  const auto revision = again.board_revision();
  REQUIRE(revision.has_value());
  CHECK_EQ(*revision, 0xa02082u);
  CHECK_EQ(again.channel().foreign(), 1u);
  CHECK_EQ(r.hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 firmware: the wait for a late answer is part of the next request's 1 s") {
  timed_rig r;
  r.hw.answer = false;
  CHECK(r.ask().error == mailbox_error::no_answer);
  // It comes after 600 ms; the request then sent has the other 400.
  r.at(600, [&] { r.late_answer(); });
  const auto silent = r.ask();
  CHECK(silent.error == mailbox_error::no_answer);
  CHECK(one_second(silent.ms));
  CHECK_EQ(r.hw.calls, 2u);
  CHECK_EQ(r.hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 firmware: a late answer that leaves no time to send ends the request busy") {
  timed_rig r;
  r.hw.answer = false;
  CHECK(r.ask().error == mailbox_error::no_answer);
  // After the late answer the mailbox takes no message.
  r.at(600, [&] {
    r.late_answer();
    r.hw.busy_reads = 100'000;
  });
  const auto full = r.ask();
  CHECK(full.error == mailbox_error::busy);
  CHECK(one_second(full.ms));
  CHECK_EQ(r.hw.calls, 1u);
  // A request with nothing to wait for first has the whole second again.
  r.hw.busy_reads = 0;
  const auto whole = r.ask();
  CHECK(whole.error == mailbox_error::no_answer);
  CHECK(one_second(whole.ms));
  CHECK_EQ(r.hw.calls, 2u);
  // The late answer comes as the time ends.
  r.at(1001, [&] { r.late_answer(); });
  CHECK(r.ask().error == mailbox_error::busy);
  CHECK_EQ(r.hw.calls, 2u);
  CHECK(!r.dev.channel().abandoned());
  r.hw.answer = true;
  CHECK(!r.ask().error);
  CHECK_EQ(r.hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 mailbox: without a clock a call takes about 1 s of looks to give up") {
  fw_rig r;
  mailbox<m::bus> mb(r.hw.s.bus());
  r.hw.answer = false;
  const auto reads = r.hw.s.reads();
  CHECK(mb.call(property_channel, 0xc0001000).error() == mailbox_error::no_answer);
  CHECK(r.hw.s.reads() - reads >= mailbox_looks - 2);
  CHECK(r.hw.s.reads() - reads <= mailbox_looks + 2);
}

TEST_CASE("bcm2835 firmware: an answer that is there when the time is up is taken") {
  timed_rig r;
  // An interrupt handler that runs for two seconds right after the request is sent.
  r.hw.firmware = [&](std::uint32_t* w, std::uint32_t n) {
    r.times.step = time::seconds(2);
    r.hw.process(w, n);
  };
  CHECK(!r.ask().error);
  CHECK(!r.dev.channel().abandoned());
}

TEST_CASE("bcm2835 firmware: board revision, memory, MAC and clock through the mailbox") {
  fw_rig r;
  auto fw = r.fw();
  const auto rev = fw.board_revision();
  REQUIRE(rev.has_value());
  CHECK_EQ(*rev, 0xa02082u);
  const auto mem = fw.arm_memory();
  REQUIRE(mem.has_value());
  CHECK_EQ(mem->base, 0u);
  CHECK_EQ(mem->size, 0x3c000000u);
  const auto mac = fw.mac_address();
  REQUIRE(mac.has_value());
  const std::array<std::uint8_t, 6> want{0xb8, 0x27, 0xeb, 0x12, 0x34, 0x56};
  CHECK(*mac == want);
  const auto uart = fw.clock_rate(clock_id::uart);
  REQUIRE(uart.has_value());
  CHECK_EQ(*uart, 48'000'000u);
  const auto power = fw.set_power(3, true);
  REQUIRE(power.has_value());
  CHECK_EQ(*power, 1u);
  // Each call cleaned the buffer before and invalidated it after.
  CHECK_EQ(m::test_memory::cleans, 5u);
  CHECK_EQ(m::test_memory::invalidates, 5u);
  CHECK_EQ(r.hw.calls, 5u);
  CHECK_EQ(r.hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 firmware: the message is the buffer's bus address with the channel") {
  fw_rig r;
  auto fw = r.fw();
  REQUIRE(fw.board_revision().has_value());
  CHECK_EQ(r.hw.last, 0xc0001000u | property_channel); // phys 0x1000 + dma offset
  CHECK(r.hw.to_arm.empty());                          // the answer was consumed
  CHECK_EQ(r.buffer[1], 0x80000000u);
}

// A buffer in part of a cache line: a neighbour's write back would undo the answer.
TEST_CASE("bcm2835 firmware: a buffer that shares a cache line is refused before it is sent") {
  fw_rig r;
  const struct {
    std::size_t first, words;
  } shared[] = {{4, 16}, {12, 20}, {0, 17}, {0, 24}, {0, 63}};
  for (const auto& s : shared) {
    firmware<m::bus, m::test_memory> fw{r.hw.s.bus(), r.buffer.subspan(s.first, s.words),
                                        0xc0000000};
    CHECK(fw.board_revision().error() == firmware_error::of(mailbox_error::misaligned));
  }
  CHECK_EQ(r.hw.calls, 0u);
  CHECK_EQ(m::test_memory::cleans + m::test_memory::invalidates, 0u);
  firmware<m::bus, m::test_memory> whole{r.hw.s.bus(), r.buffer.subspan(16, 16), 0xc0000000};
  CHECK(whole.board_revision().has_value());
  // Memory the device snoops needs only the mailbox's 16 bytes.
  firmware<m::bus, m::snooped_memory> snooped{r.hw.s.bus(), r.buffer.subspan(4, 17), 0xc0000000};
  CHECK(snooped.board_revision().has_value());
}

TEST_CASE("bcm2835 mailbox: a full mailbox, silence and other channels' messages") {
  fw_rig r;
  mailbox<m::bus> mb(r.hw.s.bus());
  r.hw.busy_reads = 3;
  CHECK(mb.call(property_channel, 0xc0001000).has_value());
  r.hw.busy_reads = mailbox_looks + 5;
  CHECK(mb.call(property_channel, 0xc0001000).error() == mailbox_error::busy);
  r.hw.busy_reads = 0;
  r.hw.answer = false;
  const auto reads = r.hw.s.reads();
  CHECK(mb.call(property_channel, 0xc0001000).error() == mailbox_error::no_answer);
  CHECK(r.hw.s.reads() - reads <= mailbox_looks + 2); // bounded
  r.hw.answer = true;
  r.hw.to_arm.push_back(0xc0001008); // the late answer, taken before the next call
  r.hw.foreign_before = {0x00000001, 0xc0002009};
  CHECK(mb.call(property_channel, 0xc0001000).has_value());
  CHECK_EQ(mb.foreign(), 2u); // channels 1 and 9 dropped, then the answer on 8
  CHECK(mb.call(property_channel, 0xc0001004).error() == mailbox_error::misaligned);
  CHECK(mb.call(property_channel, 0x1'00000000ull).error() == mailbox_error::misaligned);
  CHECK(mb.call(16, 0xc0001000).error() == mailbox_error::misaligned);
}

TEST_CASE("bcm2835 firmware: answers an earlier stage left in the mailbox are dropped") {
  fw_rig r;
  auto fw = r.fw();
  // To other buffers, and to the one this program uses too: that one must not pass for the
  // answer to a request not yet sent.
  r.hw.to_arm = {0xc0002008, 0xc0002008, 0xc0003008, 0x00000001,
                 0xc0004008, 0xc0001008, 0xc0002008, 0xc0001008};
  bool earlier_answers = false;
  r.hw.firmware = [&](std::uint32_t* w, std::uint32_t n) {
    earlier_answers = !r.hw.to_arm.empty();
    r.hw.process(w, n);
  };
  const auto revision = fw.board_revision();
  REQUIRE(revision.has_value());
  CHECK_EQ(*revision, 0xa02082u);
  CHECK(!earlier_answers);
  CHECK(r.hw.to_arm.empty());
  CHECK_EQ(fw.channel().foreign(), 8u);
  // One that comes while a call waits.
  r.hw.foreign_before = {0xc0002008};
  CHECK(fw.board_revision().has_value());
  CHECK_EQ(fw.channel().foreign(), 9u);
  // Nothing but other answers: bounded, and the call is still unanswered.
  r.hw.answer = false;
  CHECK(fw.board_revision().error() == firmware_error::of(mailbox_error::no_answer));
  CHECK(fw.channel().abandoned());
  CHECK_EQ(r.hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 mailbox: one that never says it is empty ends the call before it sends") {
  fw_rig r;
  mailbox<m::bus> mb(r.hw.s.bus());
  r.hw.never_empty = true;
  const auto reads = r.hw.s.reads();
  CHECK(mb.call(property_channel, 0xc0001000).error() == mailbox_error::busy);
  CHECK(r.hw.s.reads() - reads <= 2 * mailbox_looks + 2); // a status and a word each
  CHECK_EQ(r.hw.calls, 0u);
  CHECK(!mb.abandoned());
  r.hw.never_empty = false;
  CHECK(mb.call(property_channel, 0xc0001000).has_value());
}

// P13B-9: a call that timed out leaves its buffer to the VideoCore. The next query must
// neither rewrite that buffer nor take the late answer as its own.
TEST_CASE("bcm2835 firmware: after a timeout the buffer stays the VideoCore's until it answers") {
  fw_rig r;
  auto fw = r.fw();
  r.hw.answer = false;
  CHECK(fw.board_revision().error() == firmware_error::of(mailbox_error::no_answer));
  const std::uint32_t tag_before = r.buffer[2];
  CHECK_EQ(tag_before, tag::board_revision);
  // Still no answer: refused, nothing sent, the buffer untouched (bounded).
  r.hw.answer = true;
  CHECK(fw.arm_memory().error() == firmware_error::of(mailbox_error::abandoned));
  CHECK_EQ(r.hw.calls, 1u);
  CHECK_EQ(r.buffer[2], tag_before);
  // The late answer comes: the next query takes it as the old call's, then its own.
  r.hw.to_arm.push_back(r.hw.last);
  const auto mem = fw.arm_memory();
  REQUIRE(mem.has_value());
  CHECK_EQ(mem->size, 0x3c000000u);
  CHECK(r.hw.to_arm.empty()); // no answer left behind for a later call to take
  CHECK_EQ(r.hw.calls, 2u);
  CHECK_EQ(r.hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 firmware: an unknown tag and an unprocessed buffer are errors") {
  fw_rig r;
  auto fw = r.fw();
  r.hw.answer_tags = false;
  const auto rev = fw.board_revision();
  REQUIRE(!rev.has_value());
  CHECK(rev.error() == firmware_error::of(property_error::tag_unanswered));
  r.hw.answer = false;
  const auto silent = fw.board_revision();
  REQUIRE(!silent.has_value());
  CHECK(silent.error() == firmware_error::of(mailbox_error::no_answer));
}

TEST_CASE("bcm2835 property buffer: building, and a request that does not fit") {
  std::array<std::uint32_t, 8> w{};
  property_buffer b(w);
  const std::uint32_t one[] = {7};
  REQUIRE(b.add(tag::clock_rate, one, 2));
  CHECK_EQ(w[0], 32u); // size, code, tag (3), value (2), end
  CHECK_EQ(w[2], tag::clock_rate);
  CHECK_EQ(w[3], 8u);
  CHECK_EQ(w[4], 4u);
  CHECK_EQ(w[5], 7u);
  CHECK_EQ(w[7], 0u);
  CHECK(!b.add(tag::board_revision, {}, 1)); // 8 words used of 8
  b.clear();
  CHECK(!b.add(tag::board_revision, {}, 3)); // 2 + 3 + 3 + 1 = 9 words
  CHECK(b.add(tag::board_revision, {}, 2));
  std::array<std::uint32_t, 2> tiny{};
  property_buffer t(tiny);
  CHECK(!t.add(tag::board_revision, {}, 1));
}

TEST_CASE("bcm2835 property buffer: a response's sizes are checked against the buffer") {
  using pb = property_buffer;
  // size, code, [tag, bytes, code, value...], end
  std::array<std::uint32_t, 8> ok{
      32, pb::answered, tag::board_revision, 8, 0x80000004u, 0xa02082, 0, 0};
  auto v = pb::find_in(ok, tag::board_revision, 1);
  REQUIRE(v.has_value());
  CHECK_EQ(v->size(), 1u); // the response length, not the buffer's
  CHECK_EQ((*v)[0], 0xa02082u);
  CHECK(pb::find_in(ok, tag::board_revision, 2).error() == property_error::short_value);
  CHECK(pb::find_in(ok, tag::arm_memory, 1).error() == property_error::no_tag);
  auto bad = ok;
  bad[1] = 0x80000001u;
  CHECK(pb::find_in(bad, tag::board_revision, 1).error() == property_error::not_answered);
  bad = ok;
  bad[0] = 36; // past the words given
  CHECK(pb::find_in(bad, tag::board_revision, 1).error() == property_error::bad_layout);
  bad = ok;
  bad[3] = 0xfffffffcu; // the tag's buffer past the end
  CHECK(pb::find_in(bad, tag::board_revision, 1).error() == property_error::bad_layout);
  bad = ok;
  bad[3] = 7; // not a whole number of words
  CHECK(pb::find_in(bad, tag::board_revision, 1).error() == property_error::bad_layout);
  bad = ok;
  bad[4] = 0x7fffffffu; // a response length past the buffer is cut to it
  CHECK(pb::find_in(bad, tag::board_revision, 1).error() == property_error::tag_unanswered);
  bad[4] = 0xffffffffu;
  auto cut = pb::find_in(bad, tag::board_revision, 1);
  REQUIRE(cut.has_value());
  CHECK_EQ(cut->size(), 2u);
  bad = ok;
  bad[7] = tag::arm_memory; // no end tag inside the size (a tag header cut by it)
  CHECK(pb::find_in(bad, tag::arm_memory, 1).error() == property_error::bad_layout);
  CHECK(pb::find_in(std::span<const std::uint32_t>(ok).first(2), tag::board_revision, 1).error() ==
        property_error::bad_layout);
  bad = ok;
  bad[0] = 8; // smaller than a header and an end tag
  CHECK(pb::find_in(bad, tag::board_revision, 1).error() == property_error::bad_layout);
}

// --- RNG -------------------------------------------------------------------------------------

TEST_CASE("bcm2835 rng: init masks, warms up and enables; words feed hardware_source") {
  m::rng_model hw;
  rng<m::bus> dev(hw.s.bus());
  dev.init();
  CHECK_EQ(hw.s.peek(rng_regs::ctrl::offset) & 1, 1u);
  CHECK_EQ(hw.s.peek(rng_regs::int_mask::offset), 1u);
  CHECK_EQ(hw.s.peek(rng_regs::status::offset) & 0xfffff, 0x40000u); // Linux's RNG_WARMUP_COUNT
  random::hardware_source<rng_hw<m::bus>> src(rng_hw<m::bus>{&dev});
  static_assert(random::entropy_source<random::hardware_source<rng_hw<m::bus>>>);
  std::array<std::byte, 32> out{};
  REQUIRE(src.fill(out));
  CHECK_EQ(src.stats().seed_words, 4u);
  CHECK_EQ(hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 rng: a disabled or drained generator fails, bounded") {
  m::rng_model hw;
  rng<m::bus> dev(hw.s.bus()); // never initialized: no words
  std::uint32_t v = 0;
  const auto reads = hw.s.reads();
  CHECK(!dev.read(v));
  CHECK_EQ(dev.timeouts(), 1u);
  CHECK(hw.s.reads() - reads <= rng_max_polls + 1);
  dev.init();
  hw.refill = false;
  hw.fifo = {0x11111111u, 0x22222222u, 0x33333333u};
  CHECK(dev.read(v));
  CHECK_EQ(v, 0x11111111u);
  random::hardware_source<rng_hw<m::bus>> src(rng_hw<m::bus>{&dev});
  std::array<std::byte, 16> out{};
  CHECK(!src.fill(out)); // two words left: the second 64-bit word never comes
}

TEST_CASE("bcm2835 rng: a stuck generator fails the health checks") {
  m::rng_model hw;
  rng<m::bus> dev(hw.s.bus());
  dev.init();
  hw.refill = false;
  for (int i = 0; i < 40; ++i)
    hw.fifo.push_back(0xabcdabcdu);
  random::hardware_source<rng_hw<m::bus>> src(rng_hw<m::bus>{&dev});
  std::array<std::byte, 16> out{};
  CHECK(!src.fill(out));
  CHECK(src.stats().health_failures > 0);
}

TEST_CASE("bcm2835 rng: without a device the source reports nothing") {
  random::hardware_source<rng_hw<m::bus>> src(rng_hw<m::bus>{nullptr});
  std::array<std::byte, 8> out{};
  CHECK(!src.fill(out));
}

// --- PM ------------------------------------------------------------------------------------

TEST_CASE("bcm2835 pm: the watchdog resets after its timeout unless restarted") {
  m::pm_model hw;
  pm<m::bus> p(hw.s.bus());
  CHECK(p.watchdog_start(time::seconds(1)));
  CHECK_EQ(hw.wdog, 65536u); // Linux's SECS_TO_WDOG_TICKS(1)
  CHECK_EQ(hw.rstc & pm_regs::wrcfg_mask, pm_regs::wrcfg_full_reset);
  CHECK_EQ(p.watchdog_left().ns, time::seconds(1).ns);
  hw.run(60000);
  CHECK_EQ(hw.resets, 0u);
  CHECK(p.watchdog_start(time::seconds(1))); // the keep-alive
  hw.run(60000);
  CHECK_EQ(hw.resets, 0u);
  CHECK_EQ(p.watchdog_left().ns, 84'472'656); // 5536 ticks
  hw.run(5536);
  CHECK_EQ(hw.resets, 1u);
  CHECK_EQ(hw.bad_passwords, 0u);
  CHECK_EQ(hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 pm: a time the watchdog cannot count is refused, and nothing changes") {
  m::pm_model hw;
  pm<m::bus> p(hw.s.bus());
  for (const time::duration after :
       {watchdog_max + time::nanoseconds(1), time::seconds(60), time::duration::max(),
        time::duration{}, time::nanoseconds(-1), time::duration::min()})
    CHECK(!p.watchdog_start(after));
  hw.run(2'000'000);
  CHECK_EQ(hw.resets, 0u); // it was not started
  CHECK(p.watchdog_start(time::seconds(1)));
  CHECK(!p.watchdog_start(time::seconds(60)));
  CHECK_EQ(p.watchdog_left().ns, time::seconds(1).ns); // the one that runs keeps its time
  CHECK(p.watchdog_start(watchdog_max));
  CHECK_EQ(hw.wdog, watchdog_max_ticks);
  CHECK_EQ(p.watchdog_left().ns, watchdog_max.ns);
  CHECK_EQ(hw.resets, 0u);
}

TEST_CASE("bcm2835 pm: the watchdog never fires before its time") {
  m::pm_model hw;
  pm<m::bus> p(hw.s.bus());
  CHECK(p.watchdog_start(time::nanoseconds(1)));
  CHECK_EQ(hw.wdog, 1u); // no tick at all would be no watchdog
  CHECK(p.watchdog_start(time::milliseconds(1)));
  CHECK_EQ(hw.wdog, 66u); // 65.536
}

TEST_CASE("bcm2835 pm: stop, reset and power-off") {
  m::pm_model hw;
  pm<m::bus> p(hw.s.bus());
  CHECK(p.watchdog_start(time::seconds(1)));
  p.watchdog_stop();
  CHECK_EQ(p.watchdog_left().ns, 0); // though WDOG still holds its count
  CHECK_EQ(hw.wdog, 65536u);
  hw.run(1'000'000);
  CHECK_EQ(hw.resets, 0u);
  CHECK(p.watchdog_start(watchdog_max)); // reset() does not wait for it
  p.reset();
  hw.run(10);
  CHECK_EQ(hw.resets, 1u);
  CHECK_EQ(hw.power_offs, 0u);
  CHECK_EQ(hw.rsts & 0x1000, 0x1000u); // RSTS bits outside the partition kept
  p.power_off();
  hw.run(10);
  CHECK_EQ(hw.power_offs, 1u);
  CHECK_EQ(hw.resets, 1u);
  CHECK_EQ(hw.bad_passwords, 0u);
}
