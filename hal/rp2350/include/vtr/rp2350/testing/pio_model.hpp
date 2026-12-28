// A PIO block that executes, written from datasheet chapter 11, for the PIO driver's and
// programs' tests: the instruction set of 11.4 (JMP, WAIT, IN, OUT, PUSH, PULL, MOV, IRQ,
// SET), delay and side-set (11.4.1, 11.5.1), program wrapping (11.5.2), FIFOs and their
// joining (11.5.3), autopush and autopull (11.5.4), the fractional clock divider
// (11.5.5), the pin mapping and the state machines' output priority (11.5.6), the
// two-cycle input synchronisers and their bypass (11.5.6.3), and forced and EXEC'd
// instructions (11.5.7), behind the block's registers (11.7). Not for images.
//
// Pins are the block's 32 (GPIO minus GPIOBASE). The outside world drives the pins in
// `stimulus` (cycle, pin, level: the level holds from that cycle); what the block drives
// is logged in `edges` with the first cycle the pin has the new level. A pin's level is
// the block's output where it drives the pin, else the outside's. Cycle t's instructions
// see the levels of cycle t - 2 through the synchronisers (of t with the bypass), and
// their pin writes hold from cycle t + 1; a forced instruction's take effect at once.
// The synchronisers start low: run the clock for a few cycles with the state machines
// stopped to let them see levels set before the start.
//
// Not modelled, and counted in `unsupported` when a program uses them: MOV to and from
// the RX FIFO (PUT/GET and FJOIN_RX_PUT/GET), the PREV/NEXT IRQ modes, OUT_STICKY and
// inline OUT enables, the PIO's interrupt request lines' masking of IRQ flags by INTE.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>
#include <vtr/rp2350/pio.hpp>
#include <vtr/rp2350/testing/model_bus.hpp>

namespace vtr::rp2350::testing {

// One PIO block: `s.bus()` is the driver's bus, run() lets the state machines execute, and
// `edges` says what they put on the pins.
class pio_model {
public:
  using sp = space<96>;
  sp s; // the block's registers
  std::uint64_t cycle = 0;
  // A pin's level from a cycle on.
  struct event {
    std::uint64_t cycle;
    unsigned pin;
    bool level;
  };
  std::deque<event> stimulus; // in cycle order
  std::vector<event> edges;
  std::uint32_t outside = 0; // what the outside drives (after stimulus)
  std::uint32_t pad_out = 0, pad_oe = 0;
  unsigned unsupported = 0;

  pio_model();
  pio_model(const pio_model&) = delete;

  // `cycles` system clock cycles.
  void run(std::uint64_t cycles);
  // The block goes through its reset: programs, FIFOs and pins are lost. `cycle` goes on.
  void reset() noexcept;
  // Whether a state machine runs.
  [[nodiscard]] bool active() const noexcept {
    return sm_[0].enabled || sm_[1].enabled || sm_[2].enabled || sm_[3].enabled;
  }
  // Whether the line PIOx_IRQ_0 is up.
  [[nodiscard]] bool interrupt() noexcept {
    return s.bus().read<std::uint32_t>(pio::regs_::irq0_inte + 8) != 0;
  }
  // The pin's level now (the block's drive, or the outside's).
  [[nodiscard]] bool level(unsigned pin) const noexcept { return (levels() >> pin) & 1u; }
  [[nodiscard]] std::uint32_t levels() const noexcept;
  [[nodiscard]] std::uint32_t x(unsigned sm) const noexcept { return sm_[sm].x; }
  [[nodiscard]] std::uint32_t y(unsigned sm) const noexcept { return sm_[sm].y; }
  [[nodiscard]] std::uint32_t isr(unsigned sm) const noexcept { return sm_[sm].isr; }
  [[nodiscard]] std::uint32_t osr(unsigned sm) const noexcept { return sm_[sm].osr; }
  [[nodiscard]] unsigned pc(unsigned sm) const noexcept { return sm_[sm].pc; }
  [[nodiscard]] std::size_t rx_size(unsigned sm) const noexcept { return sm_[sm].rx.size(); }
  [[nodiscard]] std::size_t tx_size(unsigned sm) const noexcept { return sm_[sm].tx.size(); }
  [[nodiscard]] std::uint8_t flags() const noexcept { return irq_; }
  [[nodiscard]] std::uint16_t imem(unsigned at) const noexcept { return imem_[at]; }
  // Rising edges the block drove on `pin`, by cycle.
  [[nodiscard]] std::vector<std::uint64_t> rises(unsigned pin) const;
  [[nodiscard]] std::vector<std::uint64_t> falls(unsigned pin) const;

private:
  struct sm_state {
    std::uint32_t x = 0, y = 0, isr = 0, osr = 0;
    unsigned isr_count = 0, osr_count = 32; // the OSR starts exhausted (11.5.4)
    unsigned pc = 0, delay = 0;
    std::optional<std::uint16_t> latch; // an EXEC'd or stalled forced instruction
    bool forced_stalled = false, irq_waiting = false;
    std::uint32_t div_acc = 0;
    std::uint32_t joins = 0;
    std::deque<std::uint32_t> tx, rx;
    // What its registers and CTRL hold, kept beside them: each cycle asks for it.
    std::array<std::uint32_t, pio::regs_::sm_stride / 4> config{};
    bool enabled = false;
  };
  struct writes {
    std::uint32_t lvl_mask = 0, lvl = 0, dir_mask = 0, dir = 0;
  };
  std::array<sm_state, 4> sm_{};
  std::array<std::uint16_t, 32> imem_{};
  std::uint8_t irq_ = 0;
  std::array<std::uint32_t, 3> hist_{}; // pin levels of cycles t - 1, t - 2
  std::uint32_t seen_ = 0;

  [[nodiscard]] std::uint32_t reg(std::uint32_t off) const noexcept;
  [[nodiscard]] std::uint32_t smreg(unsigned i, std::uint32_t r) const noexcept;
  [[nodiscard]] std::uint64_t quiet_for(std::uint64_t most) const noexcept;
  [[nodiscard]] static std::uint32_t divider(const sm_state& m) noexcept;
  [[nodiscard]] unsigned tx_depth(unsigned i) const noexcept;
  [[nodiscard]] unsigned rx_depth(unsigned i) const noexcept;
  [[nodiscard]] static unsigned thresh(std::uint32_t v) noexcept { return v ? v : 32; }

  void tick();
  bool clock_enable(unsigned i) noexcept;
  void apply(const std::array<writes, 4>& w);

  void step(unsigned i, writes& w);

  enum class result { done, stalled, jumped };

  void pin_write(writes& w, bool dirs, unsigned base, unsigned count,
                 std::uint32_t data) const noexcept;
  [[nodiscard]] std::uint32_t in_pins(unsigned i) const noexcept;
  static std::uint32_t reverse(std::uint32_t v) noexcept;
  [[nodiscard]] unsigned irq_index(unsigned i, unsigned field) noexcept;
  bool push_rx(unsigned i, std::uint32_t v);

  result execute(unsigned i, std::uint16_t ins, writes& w, std::optional<std::uint16_t>& latch,
                 unsigned& delay);
  // WAIT PIN: the IN mapping without the IN_COUNT mask.
  [[nodiscard]] std::uint32_t in_pins_all(unsigned i) const noexcept;
  [[nodiscard]] bool status(unsigned i) const noexcept;

  void restart(unsigned i);

  static pio_model& self(void* c) noexcept { return *static_cast<pio_model*>(c); }
  static void w_ctrl(void* c, sp::slot& sl, std::uint64_t) noexcept;
  static std::uint64_t r_fstat(void* c, sp::slot&) noexcept;
  static std::uint64_t r_flevel(void* c, sp::slot&) noexcept;
  static void w_txf(void* c, sp::slot& sl, std::uint64_t v) noexcept;
  static std::uint64_t r_rxf(void* c, sp::slot& sl) noexcept;
  static std::uint64_t r_irq(void* c, sp::slot&) noexcept { return self(c).irq_; }
  static void w_irq(void* c, sp::slot& sl, std::uint64_t v) noexcept;
  static void w_irq_force(void* c, sp::slot&, std::uint64_t v) noexcept;
  static std::uint64_t r_padout(void* c, sp::slot&) noexcept { return self(c).pad_out; }
  static std::uint64_t r_padoe(void* c, sp::slot&) noexcept { return self(c).pad_oe; }
  static void w_imem(void* c, sp::slot& sl, std::uint64_t v) noexcept;
  static unsigned sm_of(std::uint32_t off) noexcept;
  static std::uint64_t r_execctrl(void* c, sp::slot& sl) noexcept;
  static void w_config(void* c, sp::slot& sl, std::uint64_t) noexcept;
  static void w_shiftctrl(void* c, sp::slot& sl, std::uint64_t) noexcept;
  static std::uint64_t r_addr(void* c, sp::slot& sl) noexcept;
  static std::uint64_t r_instr(void* c, sp::slot& sl) noexcept;
  static void w_instr(void* c, sp::slot& sl, std::uint64_t v) noexcept;
  static std::uint64_t r_intr(void* c, sp::slot&) noexcept;
  static std::uint64_t r_ints(void* c, sp::slot& sl) noexcept;
};

} // namespace vtr::rp2350::testing

#include <vtr/rp2350/testing/detail/pio_model_impl.hpp> // IWYU pragma: export
