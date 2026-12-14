// DWARF expressions as call frame information uses them (DWARF 5, section 2.5.1, and
// 6.4.2.2 to 6.4.2.3: DW_CFA_def_cfa_expression, DW_CFA_expression and
// DW_CFA_val_expression).
//
// Taken: literals and constants, stack operations, arithmetic and logic, comparisons,
// branches, DW_OP_deref and DW_OP_deref_size, the register-relative DW_OP_bregN and
// DW_OP_bregx, and DW_OP_nop. Not taken (`unsupported`): register locations
// (DW_OP_regN), DW_OP_call_frame_cfa, typed and TLS operations, none of which frame
// information may or does use. Values are machine words; arithmetic wraps.
//
// Bounded (the tables are input): the stack holds `expression_stack` values and a run
// executes at most `expression_steps` operations (a branch can loop); past either is
// `limit`. A branch outside the expression is `malformed`; so is a division by zero.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <type_traits>

#include <vtr/unwind/arch.hpp>
#include <vtr/unwind/encoding.hpp>

namespace vtr::unwind {

inline constexpr std::size_t expression_stack = 32;
inline constexpr std::size_t expression_steps = 1024;

namespace detail {

// One evaluation: the operand stack, the reader over the expression, the first failure.
template <class Arch, class Memory>
class expression_machine {
public:
  using word = typename Arch::word;
  using sword = std::make_signed_t<word>;

  constexpr expression_machine(section<word> sec, std::size_t begin, std::size_t end,
                               const registers<Arch>& regs, const Memory& memory) noexcept
      : sec_(sec), begin_(begin), end_(end), in_(sec, begin, end), regs_(regs), memory_(memory) {}

  constexpr std::expected<word, error> run(std::optional<word> initial) noexcept {
    if (initial) {
      push(*initial);
    }
    for (std::size_t steps = 0; !in_.at_end() && !in_.failed() && !failed; ++steps) {
      if (steps == expression_steps) {
        return std::unexpected(error::limit);
      }
      if (!operation(in_.u8())) {
        return std::unexpected(error::unsupported);
      }
    }
    if (in_.failed()) {
      return std::unexpected(in_.failure());
    }
    if (failed) {
      return std::unexpected(*failed);
    }
    if (depth == 0) {
      return std::unexpected(error::malformed);
    }
    return stack[depth - 1];
  }

private:
  // Runs one operation; false when it is not one this evaluator takes.
  constexpr bool operation(std::uint8_t op) noexcept {
    if (op >= 0x30 && op <= 0x4f) { // DW_OP_lit0..31
      push(op - 0x30U);
      return true;
    }
    if (op >= 0x70 && op <= 0x8f) { // DW_OP_breg0..31
      register_relative(op - 0x70U, in_.sleb());
      return true;
    }
    return constant(op) || stack_operation(op) || unary(op) || binary(op) || control(op);
  }

  constexpr bool constant(std::uint8_t op) noexcept {
    switch (op) {
    case 0x03:
      push(static_cast<word>(in_.fixed(sizeof(word))));
      return true; // addr
    case 0x08:
      push(static_cast<word>(in_.fixed(1)));
      return true; // const1u
    case 0x09:
      push(static_cast<word>(static_cast<std::int8_t>(in_.fixed(1))));
      return true;
    case 0x0a:
      push(static_cast<word>(in_.fixed(2)));
      return true; // const2u
    case 0x0b:
      push(static_cast<word>(static_cast<std::int16_t>(in_.fixed(2))));
      return true;
    case 0x0c:
      push(static_cast<word>(in_.fixed(4)));
      return true; // const4u
    case 0x0d:
      push(static_cast<word>(static_cast<std::int32_t>(in_.fixed(4))));
      return true;
    case 0x0e: // const8u
    case 0x0f:
      push(static_cast<word>(in_.fixed(8)));
      return true; // const8s
    case 0x10:
      push(static_cast<word>(in_.uleb()));
      return true; // constu
    case 0x11:
      push(static_cast<word>(in_.sleb()));
      return true; // consts
    default:
      return false;
    }
  }

  constexpr bool stack_operation(std::uint8_t op) noexcept {
    switch (op) {
    case 0x12: // dup
      if (need(1)) {
        push(stack[depth - 1]);
      }
      return true;
    case 0x13: // drop
      if (need(1)) {
        --depth;
      }
      return true;
    case 0x14: // over
      if (need(2)) {
        push(stack[depth - 2]);
      }
      return true;
    case 0x15: { // pick
      const std::size_t index = in_.u8();
      if (need(index + 1)) {
        push(stack[depth - 1 - index]);
      }
      return true;
    }
    case 0x16: // swap
      if (need(2)) {
        const word top = stack[depth - 1];
        stack[depth - 1] = stack[depth - 2];
        stack[depth - 2] = top;
      }
      return true;
    case 0x17: // rot: the top moves to third, the second and third move up
      if (need(3)) {
        const word top = stack[depth - 1];
        stack[depth - 1] = stack[depth - 2];
        stack[depth - 2] = stack[depth - 3];
        stack[depth - 3] = top;
      }
      return true;
    default:
      return false;
    }
  }

  constexpr bool unary(std::uint8_t op) noexcept {
    switch (op) {
    case 0x06: // deref
      if (need(1)) {
        stack[depth - 1] = load(stack[depth - 1], sizeof(word));
      }
      return true;
    case 0x94: { // deref_size
      const std::size_t size = in_.u8();
      if (size == 0 || size > sizeof(word)) {
        failed = error::malformed;
      } else if (need(1)) {
        stack[depth - 1] = load(stack[depth - 1], size);
      }
      return true;
    }
    case 0x19: // abs
      if (need(1) && static_cast<sword>(stack[depth - 1]) < 0) {
        stack[depth - 1] = static_cast<word>(word{0} - stack[depth - 1]);
      }
      return true;
    case 0x1f: // neg
      if (need(1)) {
        stack[depth - 1] = static_cast<word>(word{0} - stack[depth - 1]);
      }
      return true;
    case 0x20: // not
      if (need(1)) {
        stack[depth - 1] = static_cast<word>(~stack[depth - 1]);
      }
      return true;
    case 0x23: { // plus_uconst
      const auto addend = static_cast<word>(in_.uleb());
      if (need(1)) {
        stack[depth - 1] = static_cast<word>(stack[depth - 1] + addend);
      }
      return true;
    }
    default:
      return false;
    }
  }

  // The binary operations: `second (op) top`, the result replacing both.
  constexpr bool binary(std::uint8_t op) noexcept {
    constexpr unsigned bits = sizeof(word) * 8;
    const bool known = (op >= 0x1a && op <= 0x1e) || op == 0x21 || op == 0x22 ||
                       (op >= 0x24 && op <= 0x27) || (op >= 0x29 && op <= 0x2e);
    if (!known) {
      return false;
    }
    if (!need(2)) {
      return true;
    }
    const word top = stack[--depth];
    const word second = stack[depth - 1];
    const auto stop = static_cast<sword>(top);
    const auto ssecond = static_cast<sword>(second);
    word result = 0;
    switch (op) {
    case 0x1a:
      result = second & top;
      break;
    case 0x1b: // div, signed
      if (top == 0) {
        failed = error::malformed;
      } else if (stop == -1) {
        result = static_cast<word>(word{0} - second); // no overflow trap at the minimum
      } else {
        result = static_cast<word>(ssecond / stop);
      }
      break;
    case 0x1c:
      result = static_cast<word>(second - top);
      break;
    case 0x1d: // mod, unsigned
      if (top == 0) {
        failed = error::malformed;
      } else {
        result = second % top;
      }
      break;
    case 0x1e:
      result = static_cast<word>(second * top);
      break;
    case 0x21:
      result = second | top;
      break;
    case 0x22:
      result = static_cast<word>(second + top);
      break;
    case 0x24:
      result = top >= bits ? 0 : static_cast<word>(second << top);
      break;
    case 0x25:
      result = top >= bits ? 0 : static_cast<word>(second >> top);
      break;
    case 0x26: // shra
      result = top >= bits ? (ssecond < 0 ? ~word{0} : 0)
                           : static_cast<word>(ssecond >> static_cast<unsigned>(top));
      break;
    case 0x27:
      result = second ^ top;
      break;
    case 0x29:
      result = second == top;
      break;
    case 0x2a:
      result = ssecond >= stop;
      break;
    case 0x2b:
      result = ssecond > stop;
      break;
    case 0x2c:
      result = ssecond <= stop;
      break;
    case 0x2d:
      result = ssecond < stop;
      break;
    default:
      result = second != top;
      break; // 0x2e
    }
    stack[depth - 1] = result;
    return true;
  }

  constexpr bool control(std::uint8_t op) noexcept {
    switch (op) {
    case 0x2f: // skip
      branch(static_cast<std::int16_t>(in_.fixed(2)));
      return true;
    case 0x28: { // bra
      const auto delta = static_cast<std::int16_t>(in_.fixed(2));
      if (need(1) && stack[--depth] != 0) {
        branch(delta);
      }
      return true;
    }
    case 0x92: { // bregx
      const std::uint64_t number = in_.uleb();
      const std::int64_t offset = in_.sleb();
      if (!in_.failed()) {
        register_relative(number, offset);
      }
      return true;
    }
    case 0x96:
      return true; // nop
    default:
      return false;
    }
  }

  constexpr void push(word value) noexcept {
    if (depth == stack.size()) {
      failed = error::limit;
      return;
    }
    stack[depth++] = value;
  }

  // Whether the stack holds `count` values; else the run is malformed.
  constexpr bool need(std::size_t count) noexcept {
    if (depth < count) {
      failed = error::malformed;
      return false;
    }
    return true;
  }

  constexpr void register_relative(std::uint64_t dwarf, std::int64_t offset) noexcept {
    const std::size_t column = Arch::column(dwarf);
    if (column >= Arch::columns) {
      failed = error::bad_register;
      return;
    }
    push(static_cast<word>(regs_.value[column] + static_cast<word>(offset)));
  }

  constexpr word load(word address, std::size_t size) noexcept {
    const auto loaded = memory_.load(address, size);
    if (!loaded) {
      failed = error::memory;
      return 0;
    }
    return static_cast<word>(*loaded);
  }

  constexpr void branch(std::int16_t delta) noexcept {
    const auto target = static_cast<std::int64_t>(in_.offset()) + delta;
    if (target < static_cast<std::int64_t>(begin_) || target > static_cast<std::int64_t>(end_)) {
      failed = error::malformed;
      return;
    }
    in_ = reader<word>(sec_, static_cast<std::size_t>(target), end_);
  }

  section<word> sec_;
  std::size_t begin_; // the expression's bytes: [begin_, end_) of the section
  std::size_t end_;
  reader<word> in_;
  const registers<Arch>& regs_;
  const Memory& memory_;
  std::array<word, expression_stack> stack{};
  std::size_t depth = 0;       // values on `stack`
  std::optional<error> failed; // the first failure of an operation
};

} // namespace detail

// Evaluates the expression whose ULEB128 length is at `at` in `sec` (as CFA rules store
// it), against `regs` and `memory`; `initial`, when set, is pushed first (the CFA, for
// register rules). Returns the value on top of the stack at the end.
template <class Arch, class Memory>
constexpr std::expected<typename Arch::word, error>
evaluate(section<typename Arch::word> sec, std::size_t at, const registers<Arch>& regs,
         const Memory& memory, std::optional<typename Arch::word> initial) noexcept {
  using word = typename Arch::word;
  reader<word> head(sec, at, sec.bytes.size());
  const std::uint64_t length = head.uleb();
  if (head.failed()) {
    return std::unexpected(head.failure());
  }
  if (length > sec.bytes.size() - head.offset()) {
    return std::unexpected(error::truncated);
  }
  const std::size_t begin = head.offset();
  detail::expression_machine<Arch, Memory> machine(
      sec, begin, begin + static_cast<std::size_t>(length), regs, memory);
  return machine.run(initial);
}

} // namespace vtr::unwind
