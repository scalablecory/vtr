// The bench of rp2350_i2s_test: a PIO block and a DMA controller with one time, an ear on the
// three wires, and an i2s_transmitter over them. Time passes with each access to a register and
// in `pass`, and the driver is polled as a program does it, only while an interrupt line is up.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/i2s/i2s.hpp>
#include <vtr/i2s/testing/contract.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/rp2350/i2s.hpp>
#include <vtr/rp2350/testing/dma_model.hpp>
#include <vtr/rp2350/testing/i2s_ear.hpp>
#include <vtr/rp2350/testing/pio_model.hpp>

namespace i2s_tests {

namespace rp = vtr::rp2350;
namespace i2s = vtr::i2s;

inline constexpr std::uint32_t sys_hz = 150'000'000;
inline constexpr std::uint64_t frame_cycles = sys_hz / 48'000; // 3125, exactly
inline constexpr unsigned data_pin = 20, clock_pin = 18;

// The two models with one clock, and what hangs on the pins.
class chip_type {
public:
  // One block's registers. An access takes some cycles.
  struct bus {
    chip_type* chip;
    std::uint32_t block;
    template <vtr::regs::word T>
    [[nodiscard]] T read(std::uint32_t at) noexcept {
      chip->pass(chip->access_cycles);
      return static_cast<T>(block == rp::base::dma ? chip->dma.s.bus().read<std::uint32_t>(at)
                                                   : chip->pio.s.bus().read<std::uint32_t>(at));
    }
    template <vtr::regs::word T>
    void write(std::uint32_t at, T value) noexcept {
      chip->pass(chip->access_cycles);
      if (block == rp::base::dma)
        chip->dma.s.bus().write<std::uint32_t>(at, static_cast<std::uint32_t>(value));
      else
        chip->pio.s.bus().write<std::uint32_t>(at, static_cast<std::uint32_t>(value));
      chip->listen();
    }
  };

  explicit chip_type(unsigned slot_bits = 16) : ear(slot_bits) {
    dma.ports.push_back(
        {static_cast<std::uint32_t>(rp::base::pio0), 0x1000,
         [this](std::uint32_t at) { return pio.s.bus().read<std::uint32_t>(at); },
         [this](std::uint32_t at, std::uint32_t v) { pio.s.bus().write<std::uint32_t>(at, v); }});
    for (unsigned sm = 0; sm < 4; ++sm)
      dma.dreqs[rp::dreq::pio_tx(0, sm)] = [this, sm] {
        return !memory_is_slow && (pio.tx_size(sm) < 8 || (stale != 0 && stale-- != 0));
      };
    dma.start_steps = 4; // so the loader needs some ten cycles for its two words
  }

  bus pio_bus() noexcept { return {this, static_cast<std::uint32_t>(rp::base::pio0)}; }
  bus dma_bus() noexcept { return {this, static_cast<std::uint32_t>(rp::base::dma)}; }

  void pass(std::uint64_t cycles) {
    for (std::uint64_t left = cycles; left != 0;) {
      const std::uint64_t now = left < 32 ? left : 32;
      pio.run(now);
      if (dma.active())
        dma.step(static_cast<unsigned>(now));
      left -= now;
    }
    listen();
  }
  void listen() {
    using wire = rp::testing::i2s_ear::wire;
    for (const auto& edge : pio.edges)
      if (edge.pin == data_pin)
        ear.change(edge.cycle, wire::data, edge.level);
      else if (edge.pin == clock_pin)
        ear.change(edge.cycle, wire::bit_clock, edge.level);
      else if (edge.pin == clock_pin + 1)
        ear.change(edge.cycle, wire::word_clock, edge.level);
    pio.edges.clear();
    ear.look(pio.cycle);
  }
  // Whether one of the two interrupt lines is up.
  [[nodiscard]] bool line() { return dma.pending() != 0 || pio.interrupt(); }
  // What a correct driver never causes.
  [[nodiscard]] unsigned faults() const {
    return dma.live + dma.refused + dma.unaligned + dma.abort_triggers + dma.abort_enabled +
           dma.unordered + dma.s.faults() + pio.unsupported + pio.s.faults() + ear.faults() +
           (ear.low_at_stop ? 0 : 1);
  }

  rp::testing::pio_model pio;
  rp::testing::dma_model dma;
  rp::testing::i2s_ear ear;
  std::uint64_t access_cycles = 3;
  bool memory_is_slow = false; // no transfer to the FIFO is made
  unsigned stale = 0;          // requests that the DMA counts though the FIFO is full
};

// Where the chip sees a test's memory.
struct addresses {
  chip_type* chip;
  std::uint32_t operator()(const void* memory, std::size_t size) const {
    return chip->dma.address_of(memory, size);
  }
};

struct done_hook : vtr::detached_hook {
  bool done = false;
  done_hook() noexcept {
    on_done = [](vtr::detached_hook* h) noexcept { static_cast<done_hook*>(h)->done = true; };
  }
};

// A chip with a transmitter, polled as a program polls it.
struct bench {
  using controller_type = rp::i2s_transmitter<chip_type::bus, addresses>;
  using port_type = controller_type::port;

  vtr::fixed_buffer_pool<4096, 16> pool;
  chip_type chip;
  rp::pio::block<chip_type::bus> pio{chip.pio_bus()};
  rp::dma<chip_type::bus> copies{chip.dma_bus()};
  controller_type sound{
      pio, copies, addresses{&chip},
      rp::i2s_wiring{.sys_hz = sys_hz, .data_pin = data_pin, .clock_pin = clock_pin}};

  explicit bench(unsigned slot_bits = 16) : chip(slot_bits) {}

  // A number below `end`, from this bench's dice.
  std::uint32_t any(std::uint32_t end) {
    std::array<std::byte, 4> raw{};
    (void)dice.fill(raw);
    std::uint32_t out = 0;
    for (const std::byte each : raw)
      out = out << 8 | std::to_integer<std::uint32_t>(each);
    return out % end;
  }
  // How long the program does something else before it looks: cycles, for each time.
  std::uint64_t (*lateness)(bench&) = [](bench&) -> std::uint64_t { return 0; };
  vtr::random::seeded_source dice{1};

  // Polls while something happens, and then lets time pass to the next interrupt. False when none
  // comes for 100 frames more than what is queued.
  bool step() {
    if (sound.poll())
      return true;
    const std::uint64_t until = chip.pio.cycle + patience;
    while (!chip.line())
      if (chip.pio.cycle > until)
        return false;
      else
        chip.pass(16);
    chip.pass(lateness(*this));
    return true;
  }
  std::uint64_t patience = 1200 * frame_cycles;
  bool run(vtr::task<void> work) {
    done_hook hook;
    vtr::start_detached(std::move(work), &hook);
    while (!hook.done)
      if (!step())
        return false;
    return true;
  }
  void pass(std::uint32_t frames) { chip.pass(frames * frame_cycles); }
};

// For i2s's contract suite, whose far end is a `wire`.
struct contract_bench : bench {
  i2s::testing::wire wire;
  std::size_t told = 0;
  controller_type& controller() { return sound; }
  vtr::lease buffer() { return pool.try_acquire(); }
  i2s::testing::wire& far_end() {
    for (; told < chip.ear.frames.size(); ++told) {
      const auto& heard = chip.ear.frames[told];
      if (heard.silent()) {
        wire.silence(1);
        continue;
      }
      const std::array<std::int32_t, 2> both{heard.sample(heard.left, bits),
                                             heard.sample(heard.right, bits)};
      wire.frame(std::span<const std::int32_t>(both));
    }
    return wire;
  }
  explicit contract_bench(unsigned slot_bits = 16)
      : bench(slot_bits), bits(slot_bits == 32 ? 24 : 16) {}
  unsigned bits;
};

} // namespace i2s_tests
