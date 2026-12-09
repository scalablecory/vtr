// hal/cortex_m on the host: the CMSDK UART and timer drivers over simulated registers,
// and the time base's arithmetic across its counter's passes through zero.
#include <string>
#include <vtr/cortex_m/cmsdk_timer.hpp>
#include <vtr/cortex_m/cmsdk_uart.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
using sim = regs::sim_space<16>;
using u64 = std::uint64_t;
} // namespace

TEST_CASE(
    "cortex-m cmsdk uart: init sets the divider and only the transmitter; a stuck buffer drops") {
  struct model {
    sim s;
    std::string out;
    unsigned full_reads = 0; // STATE reads that report the buffer full
  } u;
  namespace c = cortex_m::cmsdk_uart;
  u.s.add<c::data>(
      0, nullptr,
      [](void* ctx, sim::slot&, std::uint64_t v) noexcept {
        static_cast<model*>(ctx)->out.push_back(static_cast<char>(v));
      },
      &u);
  u.s.add<c::state>(
      0,
      [](void* ctx, sim::slot&) noexcept -> std::uint64_t {
        auto& m = *static_cast<model*>(ctx);
        if (m.full_reads == 0)
          return 0;
        --m.full_reads;
        return 1; // TX buffer full
      },
      nullptr, &u);
  u.s.add<c::ctrl>(0x0f); // left with both directions and their interrupts on
  u.s.add<c::bauddiv>(0);
  c::uart uart(u.s.bus());
  uart.init(173); // 20 MHz / 115200
  CHECK_EQ(u.s.peek(0x008), 0x1u);
  CHECK_EQ(u.s.peek(0x010), 173u);
  uart.init(3); // below the minimum the UART transmits at
  CHECK_EQ(u.s.peek(0x010), u64{c::min_divider});
  u.full_reads = 3;
  CHECK(uart.put('h'));
  CHECK(uart.put('i'));
  CHECK(u.out == "hi");
  u.full_reads = 1'000'000; // never drains
  CHECK(!uart.put('!'));
  CHECK_EQ(uart.dropped(), 1u);
  CHECK(u.out == "hi");
  CHECK_EQ(u.s.faults(), 0u);
}

TEST_CASE(
    "cortex-m cmsdk timer: start loads the count and period, clears and enables; stop disables") {
  struct model {
    sim s;
    unsigned clears = 0;
  } t;
  namespace c = cortex_m::cmsdk_timer;
  t.s.add<c::ctrl>(0);
  t.s.add<c::current>(0);
  t.s.add<c::reload>(0);
  t.s.add<c::intstatus>(
      1, nullptr,
      [](void* ctx, sim::slot& sl, std::uint64_t v) noexcept {
        if (v & 1) {
          ++static_cast<model*>(ctx)->clears;
          sl.value = 0;
        }
      },
      &t);
  c::timer timer(t.s.bus());
  timer.start(1000, 0xffffffffu, true);
  CHECK_EQ(t.s.peek(0x004), 1000u);
  CHECK_EQ(t.s.peek(0x008), 0xffffffffu);
  CHECK_EQ(t.s.peek(0x000), 0x9u); // enabled, interrupt on
  CHECK_EQ(t.clears, 1u);
  CHECK(!timer.passed_zero());
  CHECK_EQ(timer.count(), 1000u);
  timer.start(5, 5, false);
  CHECK_EQ(t.s.peek(0x000), 0x1u);
  timer.stop();
  CHECK_EQ(t.s.peek(0x000), 0u);
  CHECK_EQ(t.clears, 3u);
  CHECK_EQ(t.s.faults(), 0u);
}

TEST_CASE("cortex-m time base: ticks across passes through zero, the handler's count late or not") {
  namespace c = cortex_m::cmsdk_timer;
  constexpr std::uint32_t top = 0xffffffffu;
  CHECK_EQ(c::elapsed(0, top, false), 0u);
  CHECK_EQ(c::elapsed(0, top - 10, false), 10u);
  CHECK_EQ(c::elapsed(0, 0, false), u64{top});
  // A pass the handler has not counted yet: the counter, read before the pending flag, is
  // already near the top again, so the pass happened before the read.
  CHECK_EQ(c::elapsed(0, top - 5, true), (u64{1} << 32) + 5);
  // The counter was read just before the pass (still low): not counted twice.
  CHECK_EQ(c::elapsed(0, 3, true), u64{top - 3});
  // Monotonic across the pass in both cases, at any number of earlier passes.
  for (std::uint64_t w : {std::uint64_t{0}, std::uint64_t{1}, std::uint64_t{0xfffffffe}}) {
    const auto before = c::elapsed(w, 1, false);
    const auto read_late = c::elapsed(w, top, true);    // pass seen pending
    const auto counted = c::elapsed(w + 1, top, false); // the handler has run
    CHECK(read_late > before);
    CHECK_EQ(read_late, counted);
  }
}
