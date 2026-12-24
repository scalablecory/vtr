// The drivers' per-event paths on the host, over a bus that answers at once: the
// interrupt dispatch's pending lookup, the system timer's 64-bit read, and a property
// response lookup. On the target each register access adds an uncached device read.
#include <array>
#include <cstdint>
#include <vtr/bcm2835/bsc.hpp>
#include <vtr/bcm2835/framebuffer.hpp>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/intc.hpp>
#include <vtr/bcm2835/mailbox.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/task.hpp>

namespace {
// Registers as a plain array: pending registers hold a raised line, the timer counts.
struct array_bus {
  std::uint32_t* r;
  template <vtr::regs::word T>
  T read(std::uint32_t off) const noexcept {
    if (off == 0x04 && r[0x40] == 1) // the system timer's CLO advances
      return static_cast<T>(++r[1]);
    return static_cast<T>(r[off / 4]);
  }
  template <vtr::regs::word T>
  void write(std::uint32_t off, T v) const noexcept {
    r[off / 4] = static_cast<std::uint32_t>(v);
  }
};
} // namespace

BENCHMARK("bcm2835: armctrl next pending (bank 2)", n) {
  std::array<std::uint32_t, 0x41> regs{};
  regs[0] = 1u << 9;  // basic pending: bank 2 has one
  regs[2] = 1u << 25; // PL011
  vtr::bcm2835::armctrl<array_bus> ic(array_bus{regs.data()});
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    sum += *ic.next_pending();
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("bcm2835: system timer 64-bit count", n) {
  std::array<std::uint32_t, 0x41> regs{};
  regs[0x40] = 1;
  vtr::bcm2835::system_timer<array_bus> t(array_bus{regs.data()});
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    sum += t.count();
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("bcm2835: property response lookup, third tag", n) {
  constexpr std::uint32_t a = 0x80000000u;
  const std::array<std::uint32_t, 20> resp{
      80,         a,       0x10002, 4,     a | 4, 0xa02082, 0x10005, 8, a | 8, 0,
      0x3c000000, 0x30002, 8,       a | 8, 2,     48000000, 0,       0, 0,     0};
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    sum += (*vtr::bcm2835::property_buffer::find_in(resp, 0x30002, 2))[1];
  vtr::bench::do_not_optimize(sum);
}

// Phase 13f: a GPIO pin's write (static and run-time index), and the framebuffer answer's
// checks.
BENCHMARK("bcm2835: gpio take_gpio<17> write", n) {
  std::array<std::uint32_t, 0x41> regs{};
  vtr::bcm2835::gpio_bank<array_bus> bank(array_bus{regs.data()});
  auto p = bank.take_gpio<17>();
  for (std::uint64_t i = 0; i < n; ++i)
    p->write((i & 1) != 0);
  vtr::bench::do_not_optimize(regs[7]);
}

BENCHMARK("bcm2835: gpio take_gpio(n) write", n) {
  std::array<std::uint32_t, 0x41> regs{};
  vtr::bcm2835::gpio_bank<array_bus> bank(array_bus{regs.data()});
  auto p = bank.take_gpio(40);
  for (std::uint64_t i = 0; i < n; ++i)
    p->write((i & 1) != 0);
  vtr::bench::do_not_optimize(regs[8]);
}

BENCHMARK("bcm2835: framebuffer answer checked", n) {
  namespace tag = vtr::bcm2835::tag;
  constexpr std::uint32_t a = 0x80000000u;
  const std::array<std::uint32_t, 36> resp{36 * 4,
                                           a,
                                           tag::fb_set_physical_size,
                                           8,
                                           a | 8,
                                           640,
                                           480,
                                           tag::fb_set_virtual_size,
                                           8,
                                           a | 8,
                                           640,
                                           480,
                                           tag::fb_set_depth,
                                           4,
                                           a | 4,
                                           32,
                                           tag::fb_set_pixel_order,
                                           4,
                                           a | 4,
                                           1,
                                           tag::fb_set_virtual_offset,
                                           8,
                                           a | 8,
                                           0,
                                           0,
                                           tag::fb_allocate,
                                           8,
                                           a | 8,
                                           0xfc100000u,
                                           640 * 4 * 480,
                                           tag::fb_pitch,
                                           4,
                                           a | 4,
                                           640 * 4,
                                           0,
                                           0};
  const vtr::bcm2835::fb_request q{.width = 640, .height = 480};
  const vtr::bcm2835::fb_window window{.arm_memory_end = 0x3c000000, .peripherals = 0x3f000000};
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    sum += vtr::bcm2835::parse_framebuffer(resp, q, window)->pitch;
  vtr::bench::do_not_optimize(sum);
}

// Phase 13f, the polled buses: what a poll() costs while a BSC transfer waits on the bus
// (its status read, the deadline checked), the path a caller's loop runs most.
namespace {
struct still_clock {
  [[nodiscard]] vtr::time::instant now() const noexcept { return {}; }
};
vtr::task<void> bsc_write(vtr::bcm2835::bsc<array_bus, still_clock>::device& d, vtr::lease l) {
  (void)co_await d.transfer(std::move(l), vtr::i2c::message::write(4));
}
} // namespace

BENCHMARK("bcm2835: bsc poll while a transfer waits", n) {
  std::array<std::uint32_t, 0x41> regs{};
  still_clock clock;
  vtr::bcm2835::bsc<array_bus, still_clock> ctl(array_bus{regs.data()}, clock,
                                                {.core_hz = 250'000'000});
  auto d = ctl.attach({vtr::i2c::address::seven(0x50), 100'000});
  alignas(64) static std::byte bytes[4];
  vtr::lease l = vtr::lease::borrow(bytes);
  (void)l.append(4);
  auto t = bsc_write(*d, std::move(l));
  t.handle().resume(); // submitted
  (void)ctl.poll();    // started: S reads 0 (no TXD, no DONE), so it waits
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    sum += ctl.poll() ? 1u : 0u;
  vtr::bench::do_not_optimize(sum);
}

VTR_BENCH_MAIN
