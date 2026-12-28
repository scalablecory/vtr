// The PIO program that plays I2S (datasheet chapter 11), for i2s.hpp, and the clock divider that
// it runs at.
//
// Three pins: the data, the bit clock, and the word clock on the GPIO after the bit clock. Each
// bit takes four of the state machine's cycles: two with the bit clock low, in whose first the
// data changes, and two with it high. The word clock is low for the left sample and changes one
// bit before the first bit of a sample, with the bit clock's falling edge.
//
// Before each frame the program asks whether the FIFO holds both samples of it (STATUS_SEL TX,
// status_n 2). If not, it plays a frame of zeros and raises an IRQ flag, the one with the state
// machine's number. So the clocks never stop while it runs, a sample is never played on the
// other side, and nobody has to be in time for the wires to be right.
//
// It begins with a rest of 16 bit clocks, all wires low, so that whoever listens sees the end of a
// sound that was stopped just before, and not a frame with a hole in it.
//
// The divider has a fraction of 1/256, so a cycle of the state machine is as long as the last or
// one cycle of the processor longer: at 150 MHz an edge comes at most 6.7 ns early or late, and
// this does not add up. What that gives (worked out here, not from the datasheet):
//   48 kHz, 16 bits     24.4140625, which a divider of 1/256 has exactly: no error
//   44.1 kHz, 16 bits   26.573 is wanted; 26 + 147/256 gives 44,098 Hz, 0.004 % too slow
// Another clock of the processor would not be worth it: none that its 12 MHz crystal gives makes
// 44.1 kHz exactly, and nobody hears a pitch that is off by a 25,000th.
#pragma once

#include <cstdint>
#include <optional>
#include <vtr/i2s/i2s.hpp>
#include <vtr/rp2350/pio_asm.hpp>
#include <vtr/rp2350/pio_programs.hpp>

namespace vtr::rp2350::pio {

// The addresses in the program that a driver needs.
namespace i2s_program_at {
inline constexpr unsigned left_low_bits = 2, left_count = 6, right_low_bits = 13;
inline constexpr unsigned right_count = 17;
inline constexpr unsigned begin = 16;            // the last but one bit of a silent frame
inline constexpr unsigned decide = 18, dry = 22; // it asks for the frame, and has said "dry"
inline constexpr unsigned rest = 23; // where it starts: 16 bit clocks of rest, and then `begin`
} // namespace i2s_program_at

namespace detail {
// For 32 bits a slot and samples of 31, which i2s_program changes.
inline constexpr program i2s_template = [] {
  assembler a({2, false, false}); // side-set: the bit clock, and the word clock above it
  auto real_left = a.make_label(), left = a.make_label(), real_right = a.make_label(),
       right = a.make_label(), last_but_one = a.make_label(), rest = a.make_label();
  a.bind(real_left).out(out_dst::pins, 1, {1, 0});    // 0: the right sample's last bit
  a.pull(false, true, {0, 1});                        // 1
  a.out(out_dst::null, 1, {0, 1});                    // 2: what stands above the sample
  a.wrap_target();                                    //
  a.bind(left).out(out_dst::pins, 1, {1, 0});         // 3: all bits but two
  a.jmp(jmp_cond::x_dec, left, {1, 1});               // 4
  a.out(out_dst::pins, 1, {0, 0});                    // 5: the last but one
  a.set(set_dst::x, 29, {0, 0});                      // 6
  a.jmp(jmp_cond::not_y, real_right, {1, 1});         // 7
  a.out(out_dst::pins, 1, {1, 2});                    // 8: the last, of a silent sample
  a.nop({0, 3});                                      // 9
  a.jmp(right, {0, 3});                               // 10
  a.bind(real_right).out(out_dst::pins, 1, {1, 2});   // 11: the last, of a real one
  a.pull(false, true, {0, 3});                        // 12
  a.out(out_dst::null, 1, {0, 3});                    // 13
  a.bind(right).out(out_dst::pins, 1, {1, 2});        // 14
  a.jmp(jmp_cond::x_dec, right, {1, 3});              // 15
  a.bind(last_but_one).out(out_dst::pins, 1, {0, 2}); // 16
  a.set(set_dst::x, 29, {0, 2});                      // 17
  a.mov(mov_dst::y, mov_src::status, {0, 3});         // 18: all ones when the frame is not there
  a.jmp(jmp_cond::not_y, real_left, {0, 3});          // 19
  a.out(out_dst::pins, 1, {1, 0});                    // 20
  a.mov(mov_dst::osr, mov_src::null, {0, 1});         // 21
  a.irq(false, false, 0, irq_mode::rel, {0, 1});      // 22
  a.wrap();                                           //
  a.set(set_dst::x, 7, {0, 0});                       // 23: both clocks low, for a while
  a.bind(rest).jmp(jmp_cond::x_dec, rest, {7, 0});    // 24
  a.jmp(last_but_one, {0, 0});                        // 25
  return a.finish();
}();
static_assert(i2s_template.ok() && i2s_template.length == i2s_program_at::rest + 3);

// `ins` with another number in its lowest five bits.
constexpr std::uint16_t with_operand(std::uint16_t ins, unsigned value) noexcept {
  return static_cast<std::uint16_t>((ins & ~0x1fu) | value);
}
} // namespace detail

// The program for `sample_bits` of each word in slots of `slot_bits` bit clocks, 8 <= sample_bits
// <= slot_bits <= 32. The sample is in the word's lowest bits, and zeros fill the slot after it.
constexpr program i2s_program(unsigned slot_bits, unsigned sample_bits) noexcept {
  namespace at = i2s_program_at;
  program p = detail::i2s_template;
  for (const unsigned where : {at::left_low_bits, at::right_low_bits})
    // Nothing stands above a sample of 32 bits: a nop with the same pins, as OUT cannot take 0.
    p.code[where] =
        sample_bits == 32
            ? static_cast<std::uint16_t>((p.code[where] & 0x1f00u) | detail::one(assembler{}.nop()))
            : detail::with_operand(p.code[where], 32 - sample_bits);
  for (const unsigned where : {at::left_count, at::right_count})
    p.code[where] = detail::with_operand(p.code[where], slot_bits - 3);
  return p;
}

inline constexpr unsigned i2s_cycles_per_bit = 4;
// The largest error of the frame rate that i2s_clock_for accepts, in millionths.
inline constexpr std::uint32_t i2s_rate_tolerance_ppm = 500;

// The state machine's divider for a stream, and what comes out of it.
struct i2s_clock {
  std::uint16_t whole = 1;
  std::uint8_t part = 0;        // of 256
  std::uint32_t frame_rate = 0; // the real one, rounded to 1 Hz
};

// Empty for what this program cannot play: another format than I2S, clocks from the other end, or
// a frame rate that the divider misses by more than i2s_rate_tolerance_ppm. `config` is one that
// i2s::check_config accepts.
constexpr std::optional<i2s_clock> i2s_clock_for(std::uint32_t sys_hz,
                                                 const vtr::i2s::stream_config& config) noexcept {
  if (config.format != vtr::i2s::format::i2s || config.role != vtr::i2s::role::controller)
    return std::nullopt;
  const std::uint64_t frame = 2ull * i2s_cycles_per_bit * vtr::i2s::slot_bits(config); // cycles
  const std::uint64_t have = std::uint64_t{sys_hz} * 256, want = frame * config.frame_rate;
  const std::uint64_t divider = (have + want / 2) / want;
  if (divider < 256 || divider > 0xffff'ffu)
    return std::nullopt;
  const std::uint64_t made = divider * want;
  const std::uint64_t error = made > have ? made - have : have - made;
  if (error * 1'000'000 > made * i2s_rate_tolerance_ppm)
    return std::nullopt;
  return i2s_clock{static_cast<std::uint16_t>(divider >> 8), static_cast<std::uint8_t>(divider),
                   static_cast<std::uint32_t>((have + divider * frame / 2) / (divider * frame))};
}

} // namespace vtr::rp2350::pio
