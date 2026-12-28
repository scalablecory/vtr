// Sound on a simulated Pico 2: its first PIO block and its DMA controller with one time, and an
// amplifier on three pins (decision 0278). For sim_pico.hpp, which has one. Not for images.
//
//   board.sound.connect(20, 18);          // the amplifier's DIN, and its BCLK with LRC after it
//   ... the program plays ...
//   for (const auto& frame : board.sound.heard())
//     loudest = std::max(loudest, frame.sample(frame.left, 16));
//
// The amplifier hears the pins: what the PIO says while a pin is handed to it, and otherwise what
// the pin has. So a pin that goes to its rest in the middle of a sound is heard to do so.
//
// The PIO runs cycle by cycle, but the two blocks are looked at in turns of 64 cycles, and the DMA
// makes at most 8 steps in each: it is slower than the chip's, never faster.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <vtr/pico2/testing/sim_wires.hpp>
#include <vtr/rp2350/dma.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/testing/dma_model.hpp>
#include <vtr/rp2350/testing/i2s_ear.hpp>
#include <vtr/rp2350/testing/models.hpp>
#include <vtr/rp2350/testing/pio_model.hpp>

namespace vtr::pico2::testing {

// The two blocks, and who listens.
class sim_sound {
public:
  using ear_type = rp2350::testing::i2s_ear;
  using pins_type = rp2350::testing::gpio_model;

  explicit sim_sound(const pins_type& pins) : pins_(&pins), ear_(16) {
    dma.ports.push_back(
        {static_cast<std::uint32_t>(rp2350::base::pio0), 0x1000,
         [this](std::uint32_t at) { return pio.s.bus().read<std::uint32_t>(at); },
         [this](std::uint32_t at, std::uint32_t v) { pio.s.bus().write<std::uint32_t>(at, v); }});
    for (unsigned sm = 0; sm < rp2350::pio::state_machines; ++sm)
      dma.dreqs[rp2350::dreq::pio_tx(0, sm)] = [this, sm] { return pio.tx_size(sm) < 8; };
  }
  sim_sound(const sim_sound&) = delete;
  sim_sound& operator=(const sim_sound&) = delete;

  rp2350::testing::pio_model pio;
  rp2350::testing::dma_model dma;

  // The amplifier's wires: DIN on `data`, BCLK on `clock` and LRC on the pin after it, with
  // `slot_bits` bit clocks for a sample.
  void connect(unsigned data, unsigned clock, unsigned slot_bits = 16) {
    wires_ = {data, clock, clock + 1};
    ear_ = ear_type(slot_bits);
    connected_ = true;
  }
  [[nodiscard]] const ear_type& ear() const noexcept { return ear_; }
  [[nodiscard]] const std::vector<ear_type::frame>& heard() const noexcept { return ear_.frames; }
  void forget_heard() noexcept { ear_.frames.clear(); }

  // --- for the board -------------------------------------------------------------------------
  [[nodiscard]] bool active() const noexcept { return pio.active() || dma.active(); }
  // Whether an interrupt can come out of what runs now, of those that the processor listens to.
  // The DMA ends by itself, the clocks do not.
  [[nodiscard]] bool can_interrupt(std::uint64_t enabled) const noexcept {
    return dma.active() || (pio.active() && (enabled & pio_line) != 0 &&
                            pio.s.peek(rp2350::pio::regs_::irq0_inte) != 0);
  }
  void pass(std::uint64_t cycles) {
    if (!active()) {
      pio.run(cycles);
      listen();
      return;
    }
    for (std::uint64_t left = cycles; left != 0;) {
      const std::uint64_t now = left < turn ? left : turn;
      pio.run(now);
      if (dma.active())
        dma.step(static_cast<unsigned>(now < steps_a_turn ? now : steps_a_turn));
      left -= now;
    }
    listen();
  }
  // What the pins said since the last call. After each write to a register too: it may have
  // changed what a pin is.
  void listen() {
    if (connected_) {
      for (const auto& edge : pio.edges)
        for (std::size_t n = 0; n < wires_.size(); ++n)
          if (edge.pin == wires_[n] && has_pin(edge.pin))
            tell(n, edge.cycle, edge.level);
      for (std::size_t n = 0; n < wires_.size(); ++n)
        tell(n, pio.cycle, level(wires_[n]));
      ear_.look(pio.cycle);
    }
    pio.edges.clear();
  }
  // The interrupt lines that are up (datasheet 3.2): DMA_IRQ_0 is 10, PIO0_IRQ_0 is 15.
  static constexpr std::uint64_t dma_line = 1u << 10, pio_line = 1u << 15;
  [[nodiscard]] std::uint64_t lines() noexcept {
    return (dma.pending() != 0 ? dma_line : 0u) | (pio.interrupt() ? pio_line : 0u);
  }
  // Each pin that is the PIO's is given the level that it has at this instant.
  void give_levels(pins_type& pins) const noexcept {
    for (unsigned pin = 0; pin < pin_count; ++pin)
      if (has_pin(pin))
        pins.peripheral_out[pin] = pio.level(pin) ? 1 : 0;
  }
  // The level of a pin, also of one that is the PIO's.
  [[nodiscard]] bool level(unsigned pin) const noexcept {
    return has_pin(pin) ? pio.level(pin) : pins_->level[pin];
  }
  // Whether the chip drives it, by the PIO or as any other pin.
  [[nodiscard]] bool driven(unsigned pin) const noexcept {
    return has_pin(pin) || pins_->driven(pin);
  }
  // Whether the pin goes through its pad from the PIO.
  [[nodiscard]] bool has_pin(unsigned pin) const noexcept {
    return detail::has_function(*pins_, pin, rp2350::function::pio0) &&
           ((pio.pad_oe >> pin) & 1u) != 0 &&
           (pins_->pad(pin) & (rp2350::gpio_regs::pad_iso | rp2350::gpio_regs::pad_od)) == 0;
  }
  [[nodiscard]] unsigned faults() const noexcept {
    return dma.live + dma.refused + dma.unaligned + dma.unsupported + dma.abort_triggers +
           dma.abort_enabled + dma.unordered + dma.s.faults() + pio.unsupported + pio.s.faults() +
           ear_.faults();
  }

private:
  static constexpr std::uint64_t turn = 64, steps_a_turn = 8;

  void tell(std::size_t wire, std::uint64_t cycle, bool now) {
    static constexpr std::array names{ear_type::wire::data, ear_type::wire::bit_clock,
                                      ear_type::wire::word_clock};
    if (told_[wire] != now)
      ear_.change(cycle, names[wire], now);
    told_[wire] = now;
  }

  const pins_type* pins_;
  ear_type ear_;
  bool connected_ = false;
  std::array<unsigned, 3> wires_{};
  std::array<bool, 3> told_{}; // the levels that the ear knows
};

} // namespace vtr::pico2::testing
