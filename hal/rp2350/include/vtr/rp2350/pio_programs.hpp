// The PIO programs of the GPSDO HAT's measurement core (hardware profile, "The RP2350"):
//
//   edge_capture  timestamps rising edges of one pin in system clock cycles: X counts down
//                 once every two cycles without a break, the pin is sampled on every even
//                 cycle, and the X of the sample that saw the edge goes to the RX FIFO.
//                 Resolution two cycles (13.3 ns at 150 MHz); the TDCs carry the sub-ns.
//   pps_divider   a pulse train of a fixed period and high time in system clock cycles:
//                 the OCXO PPS (clk_sys = 15 x 10 MHz, so 150 000 000 cycles a second).
//   pps_placer    the same, with the length of the next period taken from the TX FIFO when
//                 a word waits there: the ensemble PPS placed to a cycle (6.67 ns), the
//                 Si5340's phase placing it finer.
//
// The programs count with JMP X-- loops, so they need a clock divider of 1. Their cycle
// counts are exact (each path is counted in the comments, and the PIO model in the tests
// executes them), so state machines enabled together share a timebase: with all three in
// one enable write, a capture's cycle and a PPS edge's cycle are on the same count.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/rp2350/pio.hpp>
#include <vtr/rp2350/pio_asm.hpp>

namespace vtr::rp2350::pio {

namespace detail {
constexpr std::uint16_t one(assembler a) noexcept { return a.finish().code[0]; }
} // namespace detail

// Single instructions the drivers force through SMx_INSTR.
inline constexpr std::uint16_t ins_pull_block = detail::one(assembler{}.pull(false, true));
inline constexpr std::uint16_t ins_mov_isr_osr =
    detail::one(assembler{}.mov(mov_dst::isr, mov_src::osr));
inline constexpr std::uint16_t ins_mov_y_osr =
    detail::one(assembler{}.mov(mov_dst::y, mov_src::osr));
inline constexpr std::uint16_t ins_mov_x_not_null =
    detail::one(assembler{}.mov(mov_dst::x, mov_op::invert, mov_src::null));
inline constexpr std::uint16_t ins_set_pindirs_1 =
    detail::one(assembler{}.set(set_dst::pindirs, 1));
inline constexpr std::uint16_t ins_set_pins_0 = detail::one(assembler{}.set(set_dst::pins, 0));

// --- edge capture --------------------------------------------------------------------------

// Cycle 2k is a sample (JMP PIN), cycle 2k + 1 a decrement of X (JMP X--), with X = X0 - k
// at the sample of cycle 2k. Every path keeps that pairing:
//   waiting for high (a0 to a3): sample, decrement; when X wraps at a1, a2 and a3 repeat
//     the pair (a3 cannot fall through: X has just wrapped);
//   capture (cap): from the sample at 2k, IN X at 2k + 1 (X0 - k), PUSH at 2k + 2, three
//     decrements at 2k + 3 to 2k + 5, then w0 samples at 2k + 6 with X = X0 - k - 3;
//   waiting for low (w0 to w2): sample (high: to w1, which decrements; low: decrement and
//     go to a0); w1 falls through to w2 when X wraps, w2 repeats the pair;
// the wrap (top: the capture's last decrement, bottom: w0) is a free jump, so a JMP X--
// whose X wraps falls through to the right place.
inline constexpr program edge_capture_program = [] {
  assembler a;
  auto w0 = a.make_label(), w1 = a.make_label(), a0 = a.make_label(), cap = a.make_label();
  a.bind(w0).wrap_target();
  a.jmp(jmp_cond::pin, w1);   //  0 w0: sample; high: still high
  a.jmp(jmp_cond::x_dec, a0); //  1     low: decrement, arm (falls through to a0 too)
  a.bind(a0);
  a.jmp(jmp_cond::pin, cap);  //  2 a0: sample; high: an edge
  a.jmp(jmp_cond::x_dec, a0); //  3 a1: decrement; falls through when X wraps
  a.jmp(jmp_cond::pin, cap);  //  4 a2
  a.jmp(jmp_cond::x_dec, a0); //  5 a3
  a.bind(cap);
  a.in(in_src::x, 32);  //  6 cap: X of the sample
  a.push(false, false); //  7 PUSH NOBLOCK: a full FIFO drops it (FDEBUG.RXSTALL)
  auto d1 = a.make_label(), d2 = a.make_label();
  a.jmp(jmp_cond::x_dec, d1); //  8
  a.bind(d1);
  a.jmp(jmp_cond::x_dec, d2); //  9
  a.bind(d2);
  a.jmp(jmp_cond::x_dec, w0); // 10 wrap top: back to w0 either way
  a.wrap();
  a.bind(w1);
  a.jmp(jmp_cond::x_dec, w0); // 11 w1: decrement; falls through when X wraps
  a.jmp(jmp_cond::pin, w1);   // 12 w2
  a.jmp(jmp_cond::x_dec, a0); // 13     low: decrement, arm
  return a.finish();
}();
static_assert(edge_capture_program.ok() && edge_capture_program.length == 14);

struct edge_capture {
  static constexpr unsigned resolution_cycles = 2;
  // The input synchroniser's latency (11.5.6.3), unless the pin's is bypassed.
  static constexpr unsigned sync_latency_cycles = 2;

  // State machine `sm` of `blk` (disabled) timestamps rising edges of `pin` (the block's
  // numbering) with the program loaded at `offset`. It starts waiting for the pin to be
  // low, so a pin already high when it starts gives no capture.
  template <regs::bus B>
  static std::expected<void, pio_error> setup(block<B>& blk, unsigned sm, unsigned offset,
                                              unsigned pin) noexcept {
    if (pin > 31)
      return std::unexpected(pio_error::bad_config);
    sm_config c;
    c.jmp_pin = static_cast<std::uint8_t>(pin);
    c.in_base = static_cast<std::uint8_t>(pin);
    if (auto r = blk.configure(sm, c, edge_capture_program, offset); !r)
      return r;
    blk.exec(sm, ins_mov_x_not_null);
    blk.jump(sm, offset); // w0
    return {};
  }
  // The cycle of the sample that saw the edge, counted from the state machine's first
  // cycle, modulo 2^33. The edge itself came within the two cycles before the sample,
  // less the synchroniser's latency: in (sample - 2 - latency, sample - latency].
  [[nodiscard]] static constexpr std::uint64_t sample_cycle(std::uint32_t captured) noexcept {
    return 2 * std::uint64_t{0xffffffffu - captured};
  }
  // The sample cycle in full, given `now`: the state machine's cycle count when the word
  // was read from the FIFO (the 64-bit timer counting clk_sys, less its value at the
  // enable). The capture is the latest cycle at or before `now` with that value modulo
  // 2^33: right while words are read within 2^33 cycles (57 s at 150 MHz) of their edge.
  [[nodiscard]] static constexpr std::uint64_t resolve(std::uint32_t captured,
                                                       std::uint64_t now) noexcept {
    constexpr std::uint64_t span = std::uint64_t{1} << 33;
    const std::uint64_t s = sample_cycle(captured);
    const std::uint64_t base = now - (now % span);
    const std::uint64_t t = base + s;
    return t <= now ? t : (base >= span ? t - span : s);
  }
};

// --- PPS divider ---------------------------------------------------------------------------

// Period = (1 + 1 + Nh + 1) + (1 + 1 + Nl + 1) cycles = Nh + Nl + 6; the pin is high for
// Nh + 3 of them (from SET PINS 1 to SET PINS 0). ISR holds Nh and Y holds Nl.
inline constexpr program pps_divider_program = [] {
  assembler a;
  auto hi = a.make_label(), lo = a.make_label();
  a.wrap_target();
  a.set(set_dst::pins, 1);             // 0
  a.mov(mov_dst::x, mov_src::isr);     // 1
  a.bind(hi).jmp(jmp_cond::x_dec, hi); // 2: Nh + 1 cycles
  a.set(set_dst::pins, 0);             // 3
  a.mov(mov_dst::x, mov_src::y);       // 4
  a.bind(lo).jmp(jmp_cond::x_dec, lo); // 5: Nl + 1 cycles
  a.wrap();
  return a.finish();
}();
static_assert(pps_divider_program.ok() && pps_divider_program.length == 6);

// --- PPS placer ----------------------------------------------------------------------------

// Period = (1 + 1 + Nh + 1) + (1 + 1 + 1 + 1 + L + 1) = Nh + L + 8, the pin high for Nh + 3.
// L is the word waiting in the TX FIFO when the low phase starts, or Y (the nominal) when
// none waits: PULL NOBLOCK on an empty FIFO copies X, just loaded from Y (11.4.7.2).
inline constexpr program pps_placer_program = [] {
  assembler a;
  auto hi = a.make_label(), lo = a.make_label();
  a.wrap_target();
  a.set(set_dst::pins, 1);             // 0
  a.mov(mov_dst::x, mov_src::isr);     // 1
  a.bind(hi).jmp(jmp_cond::x_dec, hi); // 2
  a.set(set_dst::pins, 0);             // 3
  a.mov(mov_dst::x, mov_src::y);       // 4
  a.pull(false, false);                // 5: the next period's L, or the nominal
  a.mov(mov_dst::x, mov_src::osr);     // 6
  a.bind(lo).jmp(jmp_cond::x_dec, lo); // 7
  a.wrap();
  return a.finish();
}();
static_assert(pps_placer_program.ok() && pps_placer_program.length == 8);

// A pulse train on one pin from pps_divider_program or pps_placer_program.
struct pulse_train {
  std::uint32_t period_cycles = 0;
  std::uint32_t high_cycles = 0;
};

namespace detail {
template <regs::bus B>
std::expected<void, pio_error> setup_pulse(block<B>& blk, unsigned sm, unsigned offset,
                                           unsigned pin, std::uint32_t nh, std::uint32_t nl,
                                           const program& p) noexcept {
  if (pin > 31)
    return std::unexpected(pio_error::bad_config);
  sm_config c;
  c.set_base = static_cast<std::uint8_t>(pin);
  c.set_count = 1;
  if (auto r = blk.configure(sm, c, p, offset); !r)
    return r;
  // The TX FIFO must be empty (the caller's): the forced PULLs take the two words below.
  if (!blk.put(sm, nh))
    return std::unexpected(pio_error::bad_config);
  blk.exec(sm, ins_pull_block);
  blk.exec(sm, ins_mov_isr_osr);
  if (!blk.put(sm, nl))
    return std::unexpected(pio_error::bad_config);
  blk.exec(sm, ins_pull_block);
  blk.exec(sm, ins_mov_y_osr);
  blk.exec(sm, ins_set_pins_0);
  blk.exec(sm, ins_set_pindirs_1);
  blk.jump(sm, offset);
  return {};
}
} // namespace detail

struct pps_divider {
  // The program's overhead: period = Nh + Nl + 6, high = Nh + 3.
  static constexpr std::uint32_t overhead = 6, high_overhead = 3;
  // State machine `sm` (disabled, its TX FIFO empty) drives `pin` (the block's numbering)
  // with `t`, low until enabled, the first rising edge on its first cycle.
  template <regs::bus B>
  static std::expected<void, pio_error> setup(block<B>& blk, unsigned sm, unsigned offset,
                                              unsigned pin, pulse_train t) noexcept {
    if (t.high_cycles < high_overhead || t.period_cycles < t.high_cycles ||
        t.period_cycles - t.high_cycles < overhead - high_overhead)
      return std::unexpected(pio_error::bad_config);
    return detail::setup_pulse(blk, sm, offset, pin, t.high_cycles - high_overhead,
                               t.period_cycles - t.high_cycles - (overhead - high_overhead),
                               pps_divider_program);
  }
};

struct pps_placer {
  static constexpr std::uint32_t overhead = 8, high_overhead = 3;
  // As pps_divider::setup, with the nominal period's L in Y.
  template <regs::bus B>
  static std::expected<void, pio_error> setup(block<B>& blk, unsigned sm, unsigned offset,
                                              unsigned pin, pulse_train t) noexcept {
    if (t.high_cycles < high_overhead || t.period_cycles < t.high_cycles ||
        t.period_cycles - t.high_cycles < overhead - high_overhead)
      return std::unexpected(pio_error::bad_config);
    return detail::setup_pulse(blk, sm, offset, pin, t.high_cycles - high_overhead, nominal_l(t),
                               pps_placer_program);
  }
  [[nodiscard]] static constexpr std::uint32_t nominal_l(pulse_train t) noexcept {
    return t.period_cycles - t.high_cycles - (overhead - high_overhead);
  }
  // One period `delta` cycles longer (later edges) or shorter (earlier): the word for the
  // low phase that starts next. False, sending nothing, when the shortened low phase would
  // be negative or the FIFO is full (a placement still waits).
  template <regs::bus B>
  static bool place(block<B>& blk, unsigned sm, pulse_train t, std::int64_t delta) noexcept {
    const std::int64_t l = std::int64_t{nominal_l(t)} + delta;
    if (l < 0 || l > 0xffffffffll)
      return false;
    return blk.put(sm, static_cast<std::uint32_t>(l));
  }
};

} // namespace vtr::rp2350::pio
