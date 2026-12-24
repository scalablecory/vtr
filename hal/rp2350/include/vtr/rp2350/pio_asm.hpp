// An encoder for PIO programs (datasheet 11.4, Table 1014): the nine instructions with
// their delay and side-set field, labels resolved at the end, and the .wrap_target and
// .wrap points. It is constexpr, so a program built from constants is checked and
// encoded at compile time; vtr has no third-party code in the runtime, so this replaces
// the SDK's pioasm for the programs the HAL ships (pio_programs.hpp).
//
// Addresses are relative to the program's start: the loader (pio.hpp) adds the load
// offset to every JMP, as the hardware's JMP takes an absolute address (11.4.2.3).
// A mistake (an operand out of range, a delay the side-set leaves no room for, a missing
// side-set value, an unbound label, a 33rd instruction) is recorded in `error` and the
// program refuses to load; built as a constant, static_assert(p.ok()) stops the build.
#pragma once

#include <array>
#include <cstdint>

namespace vtr::rp2350::pio {

enum class jmp_cond : std::uint8_t { always, not_x, x_dec, not_y, y_dec, x_ne_y, pin, not_osre };
enum class wait_src : std::uint8_t { gpio, pin, irq, jmppin };
enum class in_src : std::uint8_t { pins = 0, x = 1, y = 2, null = 3, isr = 6, osr = 7 };
enum class out_dst : std::uint8_t { pins, x, y, null, pindirs, pc, isr, exec };
enum class mov_dst : std::uint8_t { pins, x, y, pindirs, exec, pc, isr, osr };
enum class mov_op : std::uint8_t { none, invert, reverse };
enum class mov_src : std::uint8_t {
  pins = 0,
  x = 1,
  y = 2,
  null = 3,
  status = 5,
  isr = 6,
  osr = 7
};
enum class set_dst : std::uint8_t { pins = 0, x = 1, y = 2, pindirs = 4 };
// IRQ index modes (11.4.11): this block, the previous one, relative to the SM, the next.
enum class irq_mode : std::uint8_t { direct = 0, prev = 1, rel = 2, next = 3 };

enum class asm_error : std::uint8_t {
  none,
  too_long,       // more than 32 instructions
  operand,        // a field out of range (a bit count of 0 or past 32, SET data past 31, ...)
  delay,          // a delay that does not fit the bits the side-set leaves
  side,           // a side-set value too wide, or missing where side-set is not optional
  sideset_config, // more than 5 side-set bits with the enable
  label,          // an unbound label, or more than 16
  wrap,           // .wrap before any instruction, or the wrap target after the wrap
};

// What is wrong with a program, in words for the person who writes it.
[[nodiscard]] constexpr const char* describe(asm_error why) noexcept {
  switch (why) {
  case asm_error::none:
    return "no error";
  case asm_error::too_long:
    return "the pin program has more than 32 instructions";
  case asm_error::operand:
    return "a number in an instruction is out of its range";
  case asm_error::delay:
    return "a delay is too long: side-set pins take bits from it";
  case asm_error::side:
    return "an instruction's side-set is missing, or too large for its pins";
  case asm_error::sideset_config:
    return "more side-set pins than an instruction has bits for";
  case asm_error::label:
    return "a jump goes to a label that is nowhere, or there are too many labels";
  case asm_error::wrap:
    return "the pin program's loop ends before it begins";
  }
  return "unknown error";
}

// The program's side-set (11.5.1): `count` data bits, an enable bit on top when
// `optional`, written to pin directions instead of levels when `pindirs`.
struct sideset {
  std::uint8_t count = 0;
  bool optional = false;
  bool pindirs = false;
  // PINCTRL_SIDESET_COUNT: inclusive of the enable bit (Table 1056).
  [[nodiscard]] constexpr unsigned field_bits() const noexcept {
    return count + (optional ? 1u : 0u);
  }
};

struct program {
  std::array<std::uint16_t, 32> code{};
  std::uint8_t length = 0;
  std::uint8_t wrap_target = 0; // relative to the start
  std::uint8_t wrap = 0;        // the last instruction before wrapping, relative
  sideset side{};
  asm_error error = asm_error::none;
  [[nodiscard]] constexpr bool ok() const noexcept {
    return error == asm_error::none && length > 0;
  }
};

// Delay cycles and the side-set value of one instruction (side < 0: none).
struct extra {
  unsigned delay = 0;
  int side = -1;
};

class assembler {
public:
  struct label {
    std::uint8_t id = 0xff;
  };

  constexpr explicit assembler(sideset s = {}) noexcept {
    p_.side = s;
    if (s.field_bits() > 5 || (s.optional && s.count == 0))
      fail(asm_error::sideset_config);
  }

  constexpr label make_label() noexcept {
    if (labels_ == bound_.size()) {
      fail(asm_error::label);
      return {};
    }
    bound_[labels_] = 0xff;
    return label{static_cast<std::uint8_t>(labels_++)};
  }
  // The next instruction's address is `l`.
  constexpr assembler& bind(label l) noexcept {
    if (l.id >= labels_)
      fail(asm_error::label);
    else
      bound_[l.id] = p_.length;
    return *this;
  }
  constexpr assembler& wrap_target() noexcept {
    p_.wrap_target = p_.length;
    has_target_ = true;
    return *this;
  }
  // The instruction just emitted is the last before the wrap.
  constexpr assembler& wrap() noexcept {
    if (p_.length == 0)
      fail(asm_error::wrap);
    else
      p_.wrap = static_cast<std::uint8_t>(p_.length - 1);
    has_wrap_ = true;
    return *this;
  }

  constexpr assembler& jmp(jmp_cond c, label target, extra e = {}) noexcept {
    if (target.id >= labels_)
      fail(asm_error::label);
    else
      fixup_[p_.length] = target.id;
    return emit(0b000, static_cast<unsigned>(c) << 5, e);
  }
  constexpr assembler& jmp(label target, extra e = {}) noexcept {
    return jmp(jmp_cond::always, target, e);
  }
  // WAIT (11.4.3): GPIO and PIN indices 0 to 31; an IRQ index 0 to 7 with its mode; a
  // JMPPIN offset 0 to 3.
  constexpr assembler& wait(bool polarity, wait_src s, unsigned index, extra e = {},
                            irq_mode mode = irq_mode::direct) noexcept {
    unsigned idx = index;
    if (s == wait_src::irq) {
      if (index > 7)
        return bad(e);
      idx = (static_cast<unsigned>(mode) << 3) | index;
    } else if ((s == wait_src::jmppin && index > 3) || index > 31) {
      return bad(e);
    }
    return emit(0b001, (polarity ? 1u << 7 : 0) | static_cast<unsigned>(s) << 5 | idx, e);
  }
  constexpr assembler& in(in_src s, unsigned bits, extra e = {}) noexcept {
    if (bits < 1 || bits > 32)
      return bad(e);
    return emit(0b010, static_cast<unsigned>(s) << 5 | (bits & 31), e);
  }
  constexpr assembler& out(out_dst d, unsigned bits, extra e = {}) noexcept {
    if (bits < 1 || bits > 32)
      return bad(e);
    return emit(0b011, static_cast<unsigned>(d) << 5 | (bits & 31), e);
  }
  constexpr assembler& push(bool if_full = false, bool block = true, extra e = {}) noexcept {
    return emit(0b100, (if_full ? 1u << 6 : 0) | (block ? 1u << 5 : 0), e);
  }
  constexpr assembler& pull(bool if_empty = false, bool block = true, extra e = {}) noexcept {
    return emit(0b100, 1u << 7 | (if_empty ? 1u << 6 : 0) | (block ? 1u << 5 : 0), e);
  }
  constexpr assembler& mov(mov_dst d, mov_op op, mov_src s, extra e = {}) noexcept {
    return emit(0b101,
                static_cast<unsigned>(d) << 5 | static_cast<unsigned>(op) << 3 |
                    static_cast<unsigned>(s),
                e);
  }
  constexpr assembler& mov(mov_dst d, mov_src s, extra e = {}) noexcept {
    return mov(d, mov_op::none, s, e);
  }
  constexpr assembler& nop(extra e = {}) noexcept { return mov(mov_dst::y, mov_src::y, e); }
  // IRQ (11.4.11): set (or with `wait`, set and wait for it to clear), or clear.
  constexpr assembler& irq(bool clear, bool wait, unsigned index, irq_mode mode = irq_mode::direct,
                           extra e = {}) noexcept {
    if (index > 7)
      return bad(e);
    return emit(
        0b110,
        (clear ? 1u << 6 : 0) | (wait ? 1u << 5 : 0) | static_cast<unsigned>(mode) << 3 | index, e);
  }
  constexpr assembler& set(set_dst d, unsigned value, extra e = {}) noexcept {
    if (value > 31)
      return bad(e);
    return emit(0b111, static_cast<unsigned>(d) << 5 | value, e);
  }

  // The program with every JMP's label resolved; without a .wrap, the wrap is the last
  // instruction and the target the first (the hardware's free loop).
  [[nodiscard]] constexpr program finish() const noexcept {
    program p = p_;
    if (!has_wrap_ && p.length > 0)
      p.wrap = static_cast<std::uint8_t>(p.length - 1);
    if (!has_target_)
      p.wrap_target = 0;
    if (p.wrap_target > p.wrap && p.error == asm_error::none)
      p.error = asm_error::wrap;
    for (unsigned i = 0; i < p.length; ++i) {
      if (fixup_[i] == 0xff)
        continue;
      const std::uint8_t at = bound_[fixup_[i]];
      if (at == 0xff || at >= 32) {
        if (p.error == asm_error::none)
          p.error = asm_error::label;
        continue;
      }
      p.code[i] = static_cast<std::uint16_t>(p.code[i] | at);
    }
    return p;
  }

private:
  constexpr void fail(asm_error e) noexcept {
    if (p_.error == asm_error::none)
      p_.error = e;
  }
  constexpr assembler& bad(extra e) noexcept {
    fail(asm_error::operand);
    return emit(0, 0, e); // keep the addresses of what follows
  }
  // The delay/side-set field (11.4.1): side-set in the top field_bits (the enable on
  // top when optional), the delay in the rest.
  constexpr unsigned delay_side(extra e) noexcept {
    const sideset& s = p_.side;
    const unsigned side_bits = s.field_bits() > 5 ? 5 : s.field_bits();
    const unsigned delay_bits = 5 - side_bits;
    if (e.delay >= (1u << delay_bits))
      fail(asm_error::delay);
    unsigned field = e.delay & ((1u << delay_bits) - 1);
    if (e.side >= 0) {
      if (s.count == 0 || static_cast<unsigned>(e.side) >= (1u << s.count))
        fail(asm_error::side);
      else
        field |= static_cast<unsigned>(e.side) << delay_bits | (s.optional ? 1u << 4 : 0);
    } else if (s.count > 0 && !s.optional) {
      fail(asm_error::side);
    }
    return field;
  }
  constexpr assembler& emit(unsigned op, unsigned low, extra e) noexcept {
    if (p_.length == 32) {
      fail(asm_error::too_long);
      return *this;
    }
    p_.code[p_.length++] = static_cast<std::uint16_t>(op << 13 | delay_side(e) << 8 | (low & 0xff));
    return *this;
  }

  program p_{};
  std::array<std::uint8_t, 32> fixup_ = [] {
    std::array<std::uint8_t, 32> a{};
    a.fill(0xff);
    return a;
  }();
  std::array<std::uint8_t, 16> bound_{};
  unsigned labels_ = 0;
  bool has_wrap_ = false, has_target_ = false;
};

// The JMP address field of an instruction, and whether it is a JMP (top three bits 0).
constexpr bool is_jmp(std::uint16_t ins) noexcept { return (ins >> 13) == 0; }

} // namespace vtr::rp2350::pio
