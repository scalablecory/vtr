// The row interpreter: runs a CIE's initial instructions and then its FDE's call frame
// instructions up to a program counter, giving the row that holds there, the rule for
// the CFA and one rule per tracked register (DWARF 5, sections 6.4.1 and 6.4.2).
//
// Taken: every DWARF 5 call frame instruction, and the GNU extensions compilers emit
// (DW_CFA_GNU_args_size, DW_CFA_GNU_negative_offset_extended) and, on AArch64,
// DW_CFA_AARCH64_negate_ra_state (the same opcode is SPARC's window save, `unsupported`
// elsewhere). A rule for a register the descriptor does not track is passed over: the
// descriptors track every register their psABI makes callee-saved, so such a register is
// dead across a call in the code the unwinder lands in. One that saves the register is
// recorded in the row (`untracked_saved`): an x86-64 `ms_abi` function (the UEFI entry)
// saves xmm6 to xmm15, so a landing pad above it would resume without them, and the
// engine refuses that install (raise.hpp). A register the CFA or another register's rule
// reads must be tracked: else `bad_register`.
//
// Bounded: `remember_depth` nested DW_CFA_remember_state (past it, `limit`); a factored
// offset must fit 32 bits (`limit`); a restore with nothing remembered, a DW_CFA_restore
// in a CIE, or a CFA offset change while the CFA is an expression is `malformed`.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>

#include <vtr/unwind/arch.hpp>
#include <vtr/unwind/cfi.hpp>
#include <vtr/unwind/encoding.hpp>

namespace vtr::unwind {

inline constexpr std::size_t remember_depth = 4;

// How to find a register's value in the caller (DWARF 5, 6.4.1). `same_value` is also
// the default: every psABI here gives a register no rule leaves the same value in the
// caller (callee-saved registers a function does not touch; caller-saved ones are dead
// at a call).
enum class rule_kind : std::uint8_t {
  same_value,
  undefined,     // the caller's value cannot be recovered (the return address: outermost)
  offset,        // saved at CFA + value
  val_offset,    // the value is CFA + value
  in_register,   // held in the column `value`
  expression,    // saved at the address the expression at `value` computes
  val_expression // the value is what the expression at `value` computes
};

// One register's rule. `value` is a byte offset from the CFA, a column, or the section
// offset of an expression's length, by `kind`.
struct rule {
  rule_kind kind = rule_kind::same_value;
  std::int32_t value = 0;
};

// The CFA's rule: a column plus an offset, or an expression (its section offset in
// `offset`).
struct cfa_rule {
  bool expression = false;
  std::uint32_t column = 0;
  std::int64_t offset = 0;
};

// The row that holds at one program counter.
template <class Arch>
struct row {
  using word = typename Arch::word;
  cfa_rule cfa;
  std::array<rule, Arch::columns> rules{};
  std::uint64_t args_size = 0;        // DW_CFA_GNU_args_size: bytes of pushed arguments
  bool return_address_signed = false; // AArch64: the return address carries a PAC
  // A register the descriptor does not track has a rule that saves it (not same_value or
  // undefined): stepping through this row leaves that register unrestored.
  bool untracked_saved = false;
  word location = 0; // the first address the row holds at
};

namespace detail {

template <class Arch>
struct saved_rules {
  cfa_rule cfa;
  std::array<rule, Arch::columns> rules{};
  bool return_address_signed = false;
  bool untracked_saved = false;
};

// One run of a CFA program over `current`, stopping before an advance past `pc`.
template <class Arch, class Memory>
class interpreter {
public:
  using word = typename Arch::word;

  constexpr interpreter(section<word> sec, const fde<word>& f, word pc, const Memory& memory,
                        row<Arch>& current) noexcept
      : sec_(sec), fde_(f), pc_(pc), memory_(memory), current_(current) {}

  // Runs [begin, end). `initial` is the CIE's row, for DW_CFA_restore; null while the
  // CIE's own instructions run.
  constexpr std::expected<void, error> run(std::size_t begin, std::size_t end,
                                           const row<Arch>* initial) noexcept {
    reader<word> in(sec_, begin, end);
    while (!in.at_end()) {
      const std::uint8_t op = in.u8();
      const std::uint8_t low = op & 0x3fU;
      bool stop = false;
      switch (op >> 6) {
      case 1:
        stop = advance(low);
        break;
      case 2:
        set(low, rule_kind::offset, factor(in.uleb()));
        break;
      case 3:
        restore(low, initial);
        break;
      default:
        stop = extended(op, in, initial);
        break;
      }
      if (in.failed()) {
        return std::unexpected(in.failure());
      }
      if (failure_) {
        return std::unexpected(*failure_);
      }
      if (stop) {
        break;
      }
    }
    return {};
  }

private:
  // Moves the location by `units` code alignment units; true when that passes `pc` (the
  // row is complete).
  constexpr bool advance(std::uint64_t units) noexcept {
    std::uint64_t delta = 0;
    if (__builtin_mul_overflow(units, fde_.common.code_alignment, &delta) ||
        delta > std::numeric_limits<word>::max() - current_.location) {
      return true; // past the end of the address space, so past pc
    }
    const auto next = static_cast<word>(current_.location + delta);
    if (next > pc_) {
      return true;
    }
    current_.location = next;
    return false;
  }

  constexpr std::int64_t factor(std::uint64_t operand) noexcept {
    if (operand > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
      fail(error::limit);
      return 0;
    }
    return factor(static_cast<std::int64_t>(operand));
  }
  constexpr std::int64_t factor(std::int64_t operand) noexcept {
    std::int64_t out = 0;
    if (__builtin_mul_overflow(operand, fde_.common.data_alignment, &out)) {
      fail(error::limit);
      return 0;
    }
    return out;
  }

  constexpr void fail(error why) noexcept {
    if (!failure_) {
      failure_ = why;
    }
  }

  constexpr void set(std::uint64_t dwarf, rule_kind kind, std::int64_t value) noexcept {
    const std::size_t column = Arch::column(dwarf);
    if (column >= Arch::columns) {
      // An untracked register's rule: passed over (the header comment), but recorded
      // when it saves the register, for the cleanup phase to refuse.
      if (kind != rule_kind::same_value && kind != rule_kind::undefined) {
        current_.untracked_saved = true;
      }
      return;
    }
    if (value < std::numeric_limits<std::int32_t>::min() ||
        value > std::numeric_limits<std::int32_t>::max()) {
      fail(error::limit);
      return;
    }
    current_.rules[column] = rule{kind, static_cast<std::int32_t>(value)};
  }

  constexpr void restore(std::uint64_t dwarf, const row<Arch>* initial) noexcept {
    if (initial == nullptr) {
      fail(error::malformed);
      return;
    }
    const std::size_t column = Arch::column(dwarf);
    if (column < Arch::columns) {
      current_.rules[column] = initial->rules[column];
    }
  }

  // The column of a register a rule or the CFA refers to.
  constexpr std::uint32_t column_of(std::uint64_t dwarf) noexcept {
    const std::size_t column = Arch::column(dwarf);
    if (column >= Arch::columns) {
      fail(error::bad_register);
      return 0;
    }
    return static_cast<std::uint32_t>(column);
  }

  // Records an expression block's place (its length) and skips it.
  constexpr std::int64_t block(reader<word>& in) noexcept {
    const std::size_t at = in.offset();
    in.skip(in.uleb());
    if (at > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
      fail(error::limit);
    }
    return static_cast<std::int64_t>(at);
  }

  constexpr void def_cfa_offset(std::int64_t offset) noexcept {
    if (current_.cfa.expression) {
      fail(error::malformed);
      return;
    }
    current_.cfa.offset = offset;
  }

  constexpr bool extended(std::uint8_t op, reader<word>& in, const row<Arch>* initial) noexcept {
    switch (op) {
    case 0x00:
      return false; // nop
    case 0x01: {    // set_loc
      const word target = in.pointer(fde_.common.fde_encoding, memory_);
      if (in.failed()) {
        return false;
      }
      if (target > pc_) {
        return true;
      }
      current_.location = target;
      return false;
    }
    case 0x02:
      return advance(in.fixed(1));
    case 0x03:
      return advance(in.fixed(2));
    case 0x04:
      return advance(in.fixed(4));
    case 0x05: { // offset_extended
      const auto reg = in.uleb();
      set(reg, rule_kind::offset, factor(in.uleb()));
      return false;
    }
    case 0x06:
      restore(in.uleb(), initial);
      return false;
    case 0x07:
      set(in.uleb(), rule_kind::undefined, 0);
      return false;
    case 0x08:
      set(in.uleb(), rule_kind::same_value, 0);
      return false;
    case 0x09: { // register
      const auto reg = in.uleb();
      const auto from = in.uleb();
      if (!in.failed()) {
        set(reg, rule_kind::in_register, column_of(from));
      }
      return false;
    }
    case 0x0a: // remember_state
      if (depth_ == remember_depth) {
        fail(error::limit);
        return false;
      }
      stack_[depth_++] = {current_.cfa, current_.rules, current_.return_address_signed,
                          current_.untracked_saved};
      return false;
    case 0x0b: // restore_state
      if (depth_ == 0) {
        fail(error::malformed);
        return false;
      }
      --depth_;
      current_.cfa = stack_[depth_].cfa;
      current_.rules = stack_[depth_].rules;
      current_.return_address_signed = stack_[depth_].return_address_signed;
      current_.untracked_saved = stack_[depth_].untracked_saved;
      return false;
    case 0x0c: { // def_cfa
      const auto reg = in.uleb();
      const auto offset = in.uleb();
      if (offset > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        fail(error::limit);
        return false;
      }
      def_cfa(reg, static_cast<std::int64_t>(offset));
      return false;
    }
    case 0x0d: // def_cfa_register
      if (current_.cfa.expression) {
        fail(error::malformed);
        return false;
      }
      current_.cfa.column = column_of(in.uleb());
      return false;
    case 0x0e: { // def_cfa_offset
      const auto offset = in.uleb();
      if (offset > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        fail(error::limit);
        return false;
      }
      def_cfa_offset(static_cast<std::int64_t>(offset));
      return false;
    }
    case 0x0f: // def_cfa_expression
      current_.cfa = {.expression = true, .column = 0, .offset = block(in)};
      return false;
    case 0x10: { // expression
      const auto reg = in.uleb();
      set(reg, rule_kind::expression, block(in));
      return false;
    }
    case 0x11: { // offset_extended_sf
      const auto reg = in.uleb();
      set(reg, rule_kind::offset, factor(in.sleb()));
      return false;
    }
    case 0x12: { // def_cfa_sf
      const auto reg = in.uleb();
      def_cfa(reg, factor(in.sleb()));
      return false;
    }
    case 0x13:
      def_cfa_offset(factor(in.sleb()));
      return false; // def_cfa_offset_sf
    case 0x14: {    // val_offset
      const auto reg = in.uleb();
      set(reg, rule_kind::val_offset, factor(in.uleb()));
      return false;
    }
    case 0x15: { // val_offset_sf
      const auto reg = in.uleb();
      set(reg, rule_kind::val_offset, factor(in.sleb()));
      return false;
    }
    case 0x16: { // val_expression
      const auto reg = in.uleb();
      set(reg, rule_kind::val_expression, block(in));
      return false;
    }
    case 0x2d: // AArch64 negate_ra_state (SPARC GNU_window_save elsewhere)
      if constexpr (Arch::return_address_signing) {
        current_.return_address_signed = !current_.return_address_signed;
      } else {
        fail(error::unsupported);
      }
      return false;
    case 0x2e:
      current_.args_size = in.uleb();
      return false; // GNU_args_size
    case 0x2f: {    // GNU_negative_offset_extended
      const auto reg = in.uleb();
      const std::int64_t offset = factor(in.uleb());
      // set() refuses what does not fit 32 bits, so the minimum needs no negation.
      set(reg, rule_kind::offset,
          offset == std::numeric_limits<std::int64_t>::min() ? offset : -offset);
      return false;
    }
    default:
      fail(error::unsupported);
      return false;
    }
  }

  constexpr void def_cfa(std::uint64_t dwarf, std::int64_t offset) noexcept {
    current_.cfa = {.expression = false, .column = column_of(dwarf), .offset = offset};
  }

  section<word> sec_;
  const fde<word>& fde_;
  word pc_;
  const Memory& memory_;
  row<Arch>& current_;
  std::array<saved_rules<Arch>, remember_depth> stack_{};
  std::size_t depth_ = 0;
  std::optional<error> failure_;
};

} // namespace detail

// The row of `entry` at `pc` (which the caller has found inside the FDE's range).
template <class Arch, class Memory>
constexpr std::expected<row<Arch>, error>
compute_row(section<typename Arch::word> sec, const fde<typename Arch::word>& entry,
            typename Arch::word pc, const Memory& memory) noexcept {
  row<Arch> current{};
  current.location = entry.pc_begin;
  detail::interpreter<Arch, Memory> cie_run(sec, entry, pc, memory, current);
  if (auto r = cie_run.run(entry.common.instructions, entry.common.end, nullptr); !r) {
    return std::unexpected(r.error());
  }
  const row<Arch> initial = current;
  detail::interpreter<Arch, Memory> fde_run(sec, entry, pc, memory, current);
  if (auto r = fde_run.run(entry.instructions, entry.end, &initial); !r) {
    return std::unexpected(r.error());
  }
  return current;
}

} // namespace vtr::unwind
