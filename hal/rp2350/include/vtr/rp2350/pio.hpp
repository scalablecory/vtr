// One PIO block (datasheet chapter 11): its 32-instruction memory, four state machines,
// their FIFOs and configuration, and the eight IRQ flags. Programs come from pio_asm.hpp.
//
// A state machine is configured while disabled (configure), set up with instructions
// forced through SMx_INSTR (exec: they run at once, delays ignored, 11.5.7), and started
// with others in the same cycle (enable with a mask, the clock dividers restarted
// together, Table 1038), so state machines that share a timebase count from one cycle.
// A PIO block sees 32 GPIOs from GPIOBASE, 0 or 16 (Table 1070); pin numbers in a
// sm_config are the block's, GPIO minus the base.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/pio_asm.hpp>
#include <vtr/rp2350/rp2350.hpp>

namespace vtr::rp2350::pio {

namespace regs_ { // Table 1037
inline constexpr std::uint32_t ctrl = 0x000, fstat = 0x004, fdebug = 0x008, flevel = 0x00c,
                               txf0 = 0x010, rxf0 = 0x020, irq = 0x030, irq_force = 0x034,
                               input_sync_bypass = 0x038, dbg_padout = 0x03c, dbg_padoe = 0x040,
                               dbg_cfginfo = 0x044, instr_mem0 = 0x048, sm0 = 0x0c8,
                               sm_stride = 0x18, gpiobase = 0x168, intr = 0x16c, irq0_inte = 0x170,
                               irq1_inte = 0x17c;
// Within a state machine's group (Tables 1051 to 1056).
inline constexpr std::uint32_t clkdiv = 0x0, execctrl = 0x4, shiftctrl = 0x8, addr = 0xc,
                               instr = 0x10, pinctrl = 0x14;
inline constexpr std::uint32_t ctrl_sm_enable = 0, ctrl_sm_restart = 4, ctrl_clkdiv_restart = 8;
inline constexpr std::uint32_t fstat_rxfull = 0, fstat_rxempty = 8, fstat_txfull = 16,
                               fstat_txempty = 24;
inline constexpr std::uint32_t fdebug_rxstall = 0, fdebug_rxunder = 8, fdebug_txover = 16,
                               fdebug_txstall = 24;
inline constexpr std::uint32_t execctrl_exec_stalled = 1u << 31;
inline constexpr unsigned int_irq_flags = 8; // INTR, INTE and INTS: the IRQ flags at 15:8
} // namespace regs_

inline constexpr unsigned state_machines = 4, fifo_depth = 4, imem_size = 32;

// Everything SMx_CLKDIV, EXECCTRL, SHIFTCTRL and PINCTRL hold, by field.
struct sm_config {
  // Clock divider: INT + FRAC/256 system clocks per state machine cycle (1.0 to 65536).
  std::uint16_t clkdiv_int = 1;
  std::uint8_t clkdiv_frac = 0;
  // EXECCTRL (Table 1052). The wrap comes from the program and its load offset.
  std::uint8_t jmp_pin = 0;
  std::uint8_t status_sel = 0, status_n = 0;
  bool out_sticky = false;
  // SHIFTCTRL (Table 1053). Thresholds 1 to 32.
  bool autopush = false, autopull = false;
  bool in_shift_right = true, out_shift_right = true;
  std::uint8_t push_threshold = 32, pull_threshold = 32;
  bool join_tx = false, join_rx = false;
  std::uint8_t in_count = 32;
  // PINCTRL (Table 1056).
  std::uint8_t out_base = 0, out_count = 0;
  std::uint8_t set_base = 0, set_count = 0;
  std::uint8_t sideset_base = 0;
  std::uint8_t in_base = 0;
};

constexpr std::uint32_t execctrl_word(const sm_config& c, const program& p,
                                      unsigned offset) noexcept {
  return (p.side.optional ? 1u << 30 : 0) | (p.side.pindirs ? 1u << 29 : 0) |
         std::uint32_t{c.jmp_pin & 31u} << 24 | (c.out_sticky ? 1u << 17 : 0) |
         std::uint32_t{(offset + p.wrap) & 31u} << 12 |
         std::uint32_t{(offset + p.wrap_target) & 31u} << 7 |
         std::uint32_t{c.status_sel & 3u} << 5 | (c.status_n & 31u);
}
constexpr std::uint32_t shiftctrl_word(const sm_config& c) noexcept {
  return (c.join_rx ? 1u << 31 : 0) | (c.join_tx ? 1u << 30 : 0) |
         std::uint32_t{c.pull_threshold & 31u} << 25 | std::uint32_t{c.push_threshold & 31u} << 20 |
         (c.out_shift_right ? 1u << 19 : 0) | (c.in_shift_right ? 1u << 18 : 0) |
         (c.autopull ? 1u << 17 : 0) | (c.autopush ? 1u << 16 : 0) | (c.in_count & 31u);
}
constexpr std::uint32_t pinctrl_word(const sm_config& c, const program& p) noexcept {
  return std::uint32_t{p.side.field_bits()} << 29 | std::uint32_t{c.set_count & 7u} << 26 |
         std::uint32_t{c.out_count & 63u} << 20 | std::uint32_t{c.in_base & 31u} << 15 |
         std::uint32_t{c.sideset_base & 31u} << 10 | std::uint32_t{c.set_base & 31u} << 5 |
         (c.out_base & 31u);
}

enum class pio_error : std::uint8_t {
  bad_program, // the program has an assembler error
  no_room,     // it does not fit at the offset, or overlaps a loaded one
  bad_sm,      // no such state machine
  bad_config,  // a field outside its range (a divider of 0 with a fraction, 6 SET pins, ...)
  running,     // the state machine is enabled: stop it first
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(pio_error why) noexcept {
  switch (why) {
  case pio_error::bad_program:
    return "the pin program has a mistake in it";
  case pio_error::no_room:
    return "there is no room for the pin program beside the others";
  case pio_error::bad_sm:
    return "there is no such state machine";
  case pio_error::bad_config:
    return "a setting of the state machine is out of its range";
  case pio_error::running:
    return "the state machine is running: stop it first";
  }
  return "unknown error";
}

template <regs::bus B>
class block {
public:
  explicit block(B bus) noexcept : r_(bus) {}

  // Writes `p` at `offset`, its JMPs relocated. Refused if it has an error, does not fit,
  // or overlaps a program loaded before (until unload).
  std::expected<unsigned, pio_error> load(const program& p, unsigned offset) noexcept {
    if (!p.ok())
      return std::unexpected(pio_error::bad_program);
    if (offset + p.length > imem_size)
      return std::unexpected(pio_error::no_room);
    const std::uint32_t mask = ((p.length == 32 ? 0xffffffffu : (1u << p.length) - 1u)) << offset;
    if (used_ & mask)
      return std::unexpected(pio_error::no_room);
    for (unsigned i = 0; i < p.length; ++i) {
      std::uint16_t ins = p.code[i];
      if (is_jmp(ins))
        ins = static_cast<std::uint16_t>((ins & ~0x1fu) | ((ins + offset) & 0x1fu));
      r_.bus().template write<std::uint32_t>(regs_::instr_mem0 + 4 * (offset + i), ins);
    }
    used_ |= mask;
    return offset;
  }
  void unload(const program& p, unsigned offset) noexcept {
    if (offset + p.length <= imem_size)
      used_ &= ~(((p.length == 32 ? 0xffffffffu : (1u << p.length) - 1u)) << offset);
  }

  // The state machine's registers from `c` and the program loaded at `offset`. The SM
  // must be disabled; it is restarted (shift counters, ISR, delay, stalls cleared) and
  // its program counter set to the program's wrap target.
  std::expected<void, pio_error> configure(unsigned sm, const sm_config& c, const program& p,
                                           unsigned offset) noexcept {
    if (sm >= state_machines)
      return std::unexpected(pio_error::bad_sm);
    if (enabled(sm))
      return std::unexpected(pio_error::running);
    if ((c.clkdiv_int == 0 && c.clkdiv_frac != 0) || c.set_count > 5 || c.out_count > 32 ||
        c.push_threshold < 1 || c.push_threshold > 32 || c.pull_threshold < 1 ||
        c.pull_threshold > 32 || c.in_count < 1 || c.in_count > 32 || p.side.field_bits() > 5 ||
        offset + p.length > imem_size)
      return std::unexpected(pio_error::bad_config);
    const std::uint32_t g = regs_::sm0 + regs_::sm_stride * sm;
    auto& b = r_.bus();
    b.template write<std::uint32_t>(g + regs_::clkdiv, std::uint32_t{c.clkdiv_int} << 16 |
                                                           std::uint32_t{c.clkdiv_frac} << 8);
    b.template write<std::uint32_t>(g + regs_::execctrl, execctrl_word(c, p, offset));
    b.template write<std::uint32_t>(g + regs_::shiftctrl, shiftctrl_word(c));
    b.template write<std::uint32_t>(g + regs_::pinctrl, pinctrl_word(c, p));
    set_bits_ctrl(1u << (regs_::ctrl_sm_restart + sm));
    jump(sm, offset + p.wrap_target);
    return {};
  }

  // Runs `ins` on the state machine now (SMx_INSTR, 11.5.7). An instruction that stalls
  // (a PULL on an empty FIFO) stays latched until it completes: exec_stalled().
  void exec(unsigned sm, std::uint16_t ins) noexcept {
    if (sm < state_machines)
      r_.bus().template write<std::uint32_t>(regs_::sm0 + regs_::sm_stride * sm + regs_::instr,
                                             ins);
  }
  [[nodiscard]] bool exec_stalled(unsigned sm) noexcept {
    return sm < state_machines && (r_.bus().template read<std::uint32_t>(
                                       regs_::sm0 + regs_::sm_stride * sm + regs_::execctrl) &
                                   regs_::execctrl_exec_stalled) != 0;
  }
  // A JMP to `offset + target`, forced: sets the program counter.
  void jump(unsigned sm, unsigned address) noexcept {
    exec(sm, static_cast<std::uint16_t>(address & 31u));
  }
  [[nodiscard]] unsigned pc(unsigned sm) noexcept {
    return sm < state_machines ? r_.bus().template read<std::uint32_t>(
                                     regs_::sm0 + regs_::sm_stride * sm + regs_::addr) &
                                     31u
                               : 0;
  }

  // Starts the state machines in `mask` in one write, their clock dividers restarted in
  // the same write so they run in lockstep (Table 1038, CLKDIV_RESTART).
  void enable(std::uint32_t mask) noexcept {
    set_bits_ctrl((mask & 0xfu) << regs_::ctrl_sm_enable | (mask & 0xfu)
                                                               << regs_::ctrl_clkdiv_restart);
  }
  void disable(std::uint32_t mask) noexcept {
    r_.bus().template write<std::uint32_t>(regs_::ctrl + alias_clr, (mask & 0xfu)
                                                                        << regs_::ctrl_sm_enable);
  }
  [[nodiscard]] bool enabled(unsigned sm) noexcept {
    return (r_.bus().template read<std::uint32_t>(regs_::ctrl) >> sm) & 1u;
  }

  // The FIFOs. put and get do not wait: false when the TX FIFO is full or the RX FIFO is
  // empty (a write to a full FIFO would be dropped and flagged, a read of an empty one
  // returns garbage, Tables 1042 and 1043).
  bool put(unsigned sm, std::uint32_t word) noexcept {
    if (sm >= state_machines || tx_full(sm))
      return false;
    r_.bus().template write<std::uint32_t>(regs_::txf0 + 4 * sm, word);
    return true;
  }
  bool get(unsigned sm, std::uint32_t& word) noexcept {
    if (sm >= state_machines || rx_empty(sm))
      return false;
    word = r_.bus().template read<std::uint32_t>(regs_::rxf0 + 4 * sm);
    return true;
  }
  [[nodiscard]] bool tx_full(unsigned sm) noexcept { return fstat_bit(regs_::fstat_txfull + sm); }
  [[nodiscard]] bool rx_empty(unsigned sm) noexcept { return fstat_bit(regs_::fstat_rxempty + sm); }
  [[nodiscard]] unsigned rx_level(unsigned sm) noexcept {
    return (r_.bus().template read<std::uint32_t>(regs_::flevel) >> (8 * sm + 4)) & 0xfu;
  }
  [[nodiscard]] unsigned tx_level(unsigned sm) noexcept {
    return (r_.bus().template read<std::uint32_t>(regs_::flevel) >> (8 * sm)) & 0xfu;
  }
  // The sticky FIFO flags of a state machine (RXSTALL: a push to a full RX FIFO, data
  // lost on a non-blocking PUSH; RXUNDER; TXOVER; TXSTALL), cleared by the read.
  struct fifo_flags {
    bool rx_stall = false, rx_under = false, tx_over = false, tx_stall = false;
  };
  fifo_flags take_flags(unsigned sm) noexcept {
    if (sm >= state_machines)
      return {};
    const std::uint32_t v = r_.bus().template read<std::uint32_t>(regs_::fdebug);
    const std::uint32_t mine = (0x01010101u << sm) & v;
    if (mine)
      r_.bus().template write<std::uint32_t>(regs_::fdebug, mine);
    return {((v >> (regs_::fdebug_rxstall + sm)) & 1u) != 0,
            ((v >> (regs_::fdebug_rxunder + sm)) & 1u) != 0,
            ((v >> (regs_::fdebug_txover + sm)) & 1u) != 0,
            ((v >> (regs_::fdebug_txstall + sm)) & 1u) != 0};
  }

  // Throws away what is in the state machine's two FIFOs, which a change of their joining does
  // (Table 1053, FJOIN_RX). It is stopped, and nothing writes to them meanwhile.
  void clear_fifos(unsigned sm) noexcept {
    if (sm >= state_machines)
      return;
    const std::uint32_t shiftctrl = regs_::sm0 + regs_::sm_stride * sm + regs_::shiftctrl;
    r_.bus().template write<std::uint32_t>(shiftctrl + alias_xor, 1u << 31);
    r_.bus().template write<std::uint32_t>(shiftctrl + alias_xor, 1u << 31);
  }

  // GPIOBASE: 0 or 16 (Table 1070).
  bool set_gpio_base(unsigned base) noexcept {
    if (base != 0 && base != 16)
      return false;
    r_.bus().template write<std::uint32_t>(regs_::gpiobase, base);
    return true;
  }
  void bypass_input_sync(std::uint32_t pins) noexcept {
    r_.bus().template write<std::uint32_t>(regs_::input_sync_bypass, pins);
  }

  // The eight IRQ flags (Table 1044): read, and cleared by writing ones.
  [[nodiscard]] std::uint8_t irq_flags() noexcept {
    return static_cast<std::uint8_t>(r_.bus().template read<std::uint32_t>(regs_::irq));
  }
  void clear_irq(std::uint8_t mask) noexcept {
    r_.bus().template write<std::uint32_t>(regs_::irq, mask);
  }
  // Whether these flags raise the block's first line of the processor's interrupt controller
  // (PIO0_IRQ_0 is 15, PIO1_IRQ_0 17, PIO2_IRQ_0 19; datasheet 3.2).
  void enable_irq_line(std::uint8_t flags, bool on) noexcept {
    r_.bus().template write<std::uint32_t>(regs_::irq0_inte + (on ? alias_set : alias_clr),
                                           std::uint32_t{flags} << regs_::int_irq_flags);
  }

private:
  void set_bits_ctrl(std::uint32_t bits) noexcept {
    r_.bus().template write<std::uint32_t>(regs_::ctrl + alias_set, bits);
  }
  bool fstat_bit(unsigned bit) noexcept {
    return (r_.bus().template read<std::uint32_t>(regs_::fstat) >> bit) & 1u;
  }

  regs::block<B> r_;
  std::uint32_t used_ = 0;
};

} // namespace vtr::rp2350::pio
