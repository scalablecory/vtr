// Sound out of a Pico 2, for an amplifier with an I2S input such as the MAX98357A, or a converter
// for headphones: `i2s_out<20, 18>` (decision 0278).
//
//   constexpr auto speaker = pico::i2s_out<20, 18>;
//   static std::array<std::byte, i2s::bytes_for(milliseconds(20), speaker.form)> memory;
//   static pico::computer computer(speaker);
//   auto [sound] = computer.start();
//   computer.run(i2s::play(sound, memory, [&](i2s::frames block) {
//     for (i2s::stereo& frame : block)
//       frame = {left(), right()};
//   }));
//
//   i2s_out<20, 18>              48,000 frames in a second, of two samples of 16 bits
//   i2s_out<20, 18, 44'100>      another rate
//   i2s_out<20, 18, 48'000, 24>  another width: 24 or 32 bits, for a converter that takes them
//
// The wires: GPIO 20 to the amplifier's DIN, 18 to its BCLK, and the one after it, 19, to its LRC.
// They are low when nobody plays (rest.hpp), and an amplifier without a clock is silent.
//
// The part is an i2s::output, so play() of vtr/i2s/stream.hpp takes it as it is. **The samples go
// out by themselves**: with 20 ms of memory the program is asked for 10 ms at a time and has 10 ms
// to make them. When it is late the listener hears silence, never the last sound again, and the
// next block says so (`block.after_gap()`). `gaps()` counts them.
//
// The clocks begin with the first sound and go on, with zeros, until `stop()`. After it the wires
// are low again, and the next sound starts them anew.
//
// **How loud?** Full scale is what the amplifier can do, and that is far too loud for headphones.
// Begin with samples 40 dB below it, a hundredth. A sound that begins or ends anywhere but near
// zero clicks: let it swell and fade within some milliseconds.
//
// What the clock is, from the processor's 150 MHz (computed, not measured): 48,000 is exact, 44,100
// is 0.004 % slow, less than a tenth of a cent of a tone. Each edge is where it should be to within
// one cycle, 7 ns. A rate that is more than 0.05 % off does not compile.
//
// It takes the chip's first PIO block whole, and DMA channels 0 and 1. So a list has one.
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/i2s/i2s.hpp> // IWYU pragma: export
#include <vtr/io/cancel.hpp>
#include <vtr/pico2/basic_computer.hpp>
#include <vtr/pico2/parts.hpp>
#include <vtr/rp2350/dma.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/i2s.hpp>
#include <vtr/rp2350/pio.hpp>
#include <vtr/rp2350/rp2350.hpp>

namespace vtr::pico2 {

namespace detail {
// Where the chip's DMA finds the program's memory.
template <class Chip>
struct dma_addresses {
  [[no_unique_address]] Chip chip;
  std::uint32_t operator()(const void* memory, std::size_t size) const noexcept {
    return chip.dma_address(memory, size);
  }
};
} // namespace detail

// The type of `i2s_out<20, 18>`.
template <unsigned Data, unsigned Clock, std::uint32_t Rate, unsigned Bits>
struct i2s_out_t : wiring {
  static_assert(Data != Clock && Data != Clock + 1,
                "the word clock, LRC, is on the GPIO after the bit clock: take another for DIN");
  static_assert(Bits == 16 || Bits == 24 || Bits == 32,
                "samples have 16, 24 or 32 bits; in memory the last two take four bytes");
  static_assert(Rate >= 8'000 && Rate <= 192'000, "a rate of 8,000 to 192,000 frames a second");

  // What the wires carry, for i2s::bytes_for. A sample of 24 bits has 32 bit clocks, the last
  // eight with zeros: every converter knows a frame of 64, not each knows one of 48.
  static constexpr vtr::i2s::stream_config form{
      .frame_rate = Rate,
      .channels = 2,
      .sample_bits = static_cast<std::uint8_t>(Bits),
      .slot_bits = static_cast<std::uint8_t>(Bits == 16 ? 16 : 32)};
  static_assert(rp2350::pio::i2s_clock_for(processor_hz, form).has_value(),
                "the chip's clock cannot be divided into this rate: 48'000 and 44'100 work");

  static constexpr std::uint64_t pins = pin_bit<Data>() | pin_bit<Clock>() | pin_bit<Clock + 1>();
  static constexpr std::uint32_t drives = pins; // low at rest
  static constexpr std::uint32_t blocks = rp2350::reset_bit(rp2350::block_reset::pio0);
  static constexpr std::uint32_t shared = rp2350::reset_bit(rp2350::block_reset::dma);
  static constexpr std::uint64_t interrupts =
      std::uint64_t{1} << rp2350::dma_regs::interrupt_line | std::uint64_t{1} << 15; // PIO0_IRQ_0
  static constexpr bool sounds = true;

  // What start() gives for it.
  template <class Chip>
  class part {
    using registers = typename Chip::registers;
    using transmitter = rp2350::i2s_transmitter<registers, detail::dma_addresses<Chip>>;

  public:
    explicit part(const Chip& chip) noexcept
        : chip_(chip), pio_(chip.at(rp2350::base::pio0)), copies_(chip.at(rp2350::base::dma)),
          sound_(pio_, copies_, {chip},
                 {.sys_hz = processor_hz, .data_pin = Data, .clock_pin = Clock}) {}
    part(const part&) = delete;
    part& operator=(const part&) = delete;

    // An i2s::output (vtr/i2s/i2s.hpp).
    [[nodiscard]] auto write(vtr::lease samples, io::cancel_token cancel = {}) noexcept {
      return port_.write(std::move(samples), cancel);
    }
    [[nodiscard]] const vtr::i2s::stream_config& config() const noexcept { return form; }
    [[nodiscard]] std::uint32_t frame_rate() const noexcept { return port_.frame_rate(); }
    // Silence at once, also in the middle of a sound, which clicks. What plays ends with
    // `stopped`; the next write begins anew. When it returns, the chip reads none of the memory
    // any more: so the computer calls it too, at its end.
    void stop() noexcept {
      if (opened_)
        port_.stop();
    }

    // How often the listener heard silence because the program was late, since the start.
    [[nodiscard]] std::uint32_t gaps() const noexcept { return sound_.gaps(); }

    // For the computer only (parts.hpp). A start that is tried again: the port of the last one
    // closes while its blocks still run.
    void first() noexcept {
      port_ = {};
      opened_ = false;
    }
    void start(auto&) noexcept {
      auto port = sound_.open(form);
      if (!port) // the form is checked above, and nobody else has the blocks
        vtr::panic("pico2: the sound's PIO or DMA is in use");
      port_ = *std::move(port);
      opened_ = true;
      rp2350::pad_config pad;
      pad.pull_mode = rp2350::pull::none;
      pad.input = false;
      for (const unsigned pin : {Data, Clock, Clock + 1})
        (void)detail::gpio_of(chip_).configure(pin, rp2350::function::pio0, pad);
    }
    bool poll() noexcept { return sound_.poll(); }

  private:
    [[no_unique_address]] Chip chip_;
    rp2350::pio::block<registers> pio_;
    rp2350::dma<registers> copies_;
    transmitter sound_;
    typename transmitter::port port_; // before `sound_` goes
    bool opened_ = false;
  };
};
template <unsigned Data, unsigned Clock, std::uint32_t Rate = 48'000, unsigned Bits = 16>
inline constexpr i2s_out_t<Data, Clock, Rate, Bits> i2s_out{};

} // namespace vtr::pico2
