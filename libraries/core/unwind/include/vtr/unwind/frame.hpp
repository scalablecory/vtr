// Walking a stack: the cursor finds the frame a register context stands in (its FDE and
// the row at its program counter) and steps to the caller's registers by the row's
// rules (DWARF 5, section 6.4.4, "Call Frame Calling Address").
//
// The program counter of every frame but the first after a trap frame is a return
// address: the call is the instruction before it, so the FDE and the row are looked up at
// pc - 1 (a call as a function's last instruction returns past its end). A frame whose
// CIE has the "S" augmentation is a trap frame; the frame it returns to is looked up at
// its exact pc.
//
// The end of the stack is a frame with no FDE (an interrupt or entry stub,
// tools/footprint/unwind_exempt.json; or a program counter of 0) or one whose return
// address rule is "undefined". The walk is bounded by `max_frames` steps (`limit`), so a
// table that loops cannot hold the caller; a step that leaves both the stack pointer and
// the program counter unchanged is `malformed`.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>

#include <vtr/unwind/arch.hpp>
#include <vtr/unwind/cfi.hpp>
#include <vtr/unwind/encoding.hpp>
#include <vtr/unwind/expression.hpp>
#include <vtr/unwind/rows.hpp>
#include <vtr/unwind/table.hpp>

namespace vtr::unwind {

inline constexpr std::size_t max_frames = 1024;

// One frame as the unwinder stands in it: the frame's registers and what its FDE says.
// A personality routine reads and changes it through the ABI calls (abi.hpp); its
// registers are what a landing pad receives.
template <class Arch>
struct basic_context {
  using word = typename Arch::word;
  registers<Arch> regs;
  word cfa = 0;          // the frame's canonical frame address (its caller's sp at the call)
  word region_start = 0; // the FDE's first address
  word region_end = 0;
  word lsda = 0;        // the language-specific data area, 0 for none
  word personality = 0; // the personality routine, 0 for none
  std::uint64_t args_size = 0;
  bool exact_pc = false;     // pc is not a return address (the frame a trap frame returns to)
  bool signal_frame = false; // this frame's CIE says "S"
  bool located = false;      // an FDE covers pc; the fields above it are valid
};

// A cursor over one stack. `tables` and `memory` must outlive it.
template <class Arch, class Memory>
class cursor {
public:
  using word = typename Arch::word;

  constexpr cursor(const tables<word>& image, const Memory& memory,
                   const registers<Arch>& start) noexcept
      : tables_(image), memory_(memory) {
    context_.regs = start;
  }

  [[nodiscard]] constexpr basic_context<Arch>& context() noexcept { return context_; }
  [[nodiscard]] constexpr const basic_context<Arch>& context() const noexcept { return context_; }

  // Finds the frame's FDE and row. Returns false at the end of the stack (pc 0, or no
  // FDE covers it); `context()` then has only its registers.
  constexpr std::expected<bool, error> locate() noexcept {
    context_.located = false;
    const word pc = context_.regs.pc;
    if (pc == 0) {
      return false;
    }
    const word lookup = context_.exact_pc ? pc : static_cast<word>(pc - 1);
    auto f = find_fde(tables_, lookup, memory_);
    if (!f) {
      if (f.error() == error::no_entry) {
        return false;
      }
      return std::unexpected(f.error());
    }
    auto r = compute_row<Arch>(tables_.eh_frame, *f, lookup, memory_);
    if (!r) {
      return std::unexpected(r.error());
    }
    row_ = *r;
    return_column_ = Arch::column(f->common.return_column);
    if (return_column_ >= Arch::columns) {
      return std::unexpected(error::bad_register);
    }
    auto cfa = frame_address();
    if (!cfa) {
      return std::unexpected(cfa.error());
    }
    context_.cfa = *cfa;
    context_.region_start = f->pc_begin;
    context_.region_end = f->pc_end;
    context_.lsda = f->lsda;
    context_.personality = f->common.personality;
    context_.args_size = row_.args_size;
    context_.signal_frame = f->common.signal_frame;
    context_.located = true;
    return true;
  }

  // Moves to the caller: its registers from the located frame's row. An undefined return
  // address leaves pc 0, which the next locate() reports as the end of the stack.
  constexpr std::expected<void, error> step() noexcept {
    if (!context_.located) {
      return std::unexpected(error::no_entry);
    }
    if (++steps_ > max_frames) {
      return std::unexpected(error::limit);
    }
    const registers<Arch>& old = context_.regs;
    registers<Arch> next = old;
    next.value[Arch::stack_pointer] = context_.cfa;
    for (std::size_t column = 0; column < Arch::columns; ++column) {
      const rule r = row_.rules[column];
      switch (r.kind) {
      case rule_kind::same_value:
        break;
      case rule_kind::undefined:
        next.value[column] = 0;
        break;
      case rule_kind::offset: {
        const auto v = memory_.load(static_cast<word>(context_.cfa + static_cast<word>(r.value)),
                                    sizeof(word));
        if (!v) {
          return std::unexpected(error::memory);
        }
        next.value[column] = static_cast<word>(*v);
        break;
      }
      case rule_kind::val_offset:
        next.value[column] = static_cast<word>(context_.cfa + static_cast<word>(r.value));
        break;
      case rule_kind::in_register:
        next.value[column] = old.value[static_cast<std::size_t>(r.value)];
        break;
      case rule_kind::expression:
      case rule_kind::val_expression: {
        auto v = evaluate<Arch>(tables_.eh_frame, static_cast<std::size_t>(r.value), old, memory_,
                                context_.cfa);
        if (!v) {
          return std::unexpected(v.error());
        }
        if (r.kind == rule_kind::val_expression) {
          next.value[column] = *v;
          break;
        }
        const auto loaded = memory_.load(*v, sizeof(word));
        if (!loaded) {
          return std::unexpected(error::memory);
        }
        next.value[column] = static_cast<word>(*loaded);
        break;
      }
      }
    }
    // An undefined return address reads 0 (its rule above): the end of the stack.
    if (row_.return_address_signed && row_.rules[return_column_].kind != rule_kind::undefined) {
      return std::unexpected(error::unsupported); // no PAC stripping: no image signs
    }
    next.pc = next.value[return_column_];
    if (next.pc == old.pc && next.value[Arch::stack_pointer] == old.value[Arch::stack_pointer]) {
      return std::unexpected(error::malformed);
    }
    const bool trap = context_.signal_frame;
    crossed_untracked_ = crossed_untracked_ || row_.untracked_saved;
    context_ = {};
    context_.regs = next;
    context_.exact_pc = trap;
    return {};
  }

  // The located frame's row (for tests and for a personality's diagnostics).
  [[nodiscard]] constexpr const row<Arch>& current_row() const noexcept { return row_; }

  // Whether a step so far left a frame whose row saves a register the descriptor does not
  // track: the current frame's value of that register is not the one it had (rows.hpp).
  [[nodiscard]] constexpr bool crossed_untracked() const noexcept { return crossed_untracked_; }

private:
  constexpr std::expected<word, error> frame_address() const noexcept {
    const cfa_rule& c = row_.cfa;
    if (c.expression) {
      return evaluate<Arch>(tables_.eh_frame, static_cast<std::size_t>(c.offset), context_.regs,
                            memory_, std::nullopt);
    }
    return static_cast<word>(context_.regs.value[c.column] + static_cast<word>(c.offset));
  }

  const tables<word>& tables_;
  const Memory& memory_;
  basic_context<Arch> context_;
  row<Arch> row_{};
  std::size_t return_column_ = 0;
  std::size_t steps_ = 0;
  bool crossed_untracked_ = false; // sticky: see crossed_untracked()
};

} // namespace vtr::unwind
