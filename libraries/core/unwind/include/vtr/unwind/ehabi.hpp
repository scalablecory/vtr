// The Arm EHABI's unwind tables and frame unwinding instructions ("Exception Handling ABI
// for the Arm Architecture", IHI 0038): the .ARM.exidx index search (section 6), the
// entry an index word names (6.3; the compact model's three personality routines, 6.3
// and 9.2; the generic model's routine and its data), and the interpreter of the unwinding
// instructions (10.3) over the virtual register set (7.5, its core class).
//
// Portable: the tables are `section`s at their image addresses and the stack is read
// through a memory policy (encoding.hpp), so everything is tested on any host. Every
// read of a table is bounded by its section and every stack load goes through the
// policy: a corrupt index, entry or instruction stream is an `error`, never a read
// outside them. An instruction stream is at most 1,022 bytes (two, then 255 words of
// four), so the interpreter is bounded by its input.
//
// The generic model's data follows GCC's and Clang's layout (the ABI leaves it to the
// routine): after the routine's word, one word whose top byte counts the words of
// unwinding instructions after it and whose low three bytes are the first three
// instructions; then those words; then the routine's own data (the C++ LSDA).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>

#include <vtr/unwind/arch.hpp>
#include <vtr/unwind/encoding.hpp>

namespace vtr::unwind::ehabi {

using word = arm::word;

// An image's EHABI tables: the index, 8-byte entries sorted by the function each starts,
// and the table entries too long to sit in it.
struct tables {
  section<word> exidx;
  section<word> extab;
};

// An index word that marks a function no unwind may pass (EXIDX_CANTUNWIND, 6.3).
inline constexpr word cant_unwind_word = 1;

// What an index entry says about its function.
enum class model : std::uint8_t {
  cant_unwind, // EXIDX_CANTUNWIND: the end of the stack for this unwinder
  compact,     // one of __aeabi_unwind_cpp_pr0, pr1, pr2 (`personality_index`)
  generic      // a personality routine named by address (`personality`)
};

// One function's entry, decoded: where its unwinding instructions are and what follows
// them. Addresses are the image's.
struct entry {
  word fnstart = 0;
  model kind = model::cant_unwind;
  std::uint8_t personality_index = 0; // compact: 0, 1 or 2
  word personality = 0;               // generic: the routine's address
  // The table entry: the index's second word when the entry sits inline there, else its
  // first word in .ARM.extab (the UCB's pr_cache.ehtp).
  word ehtp = 0;
  bool inline_entry = false; // pr_cache.additional's bit 0
  word opcodes = 0;          // the word holding the first unwinding instructions
  std::uint8_t first_bytes = 0; // instructions in that word: 3 (pr0, generic) or 2 (pr1, pr2)
  std::uint8_t more_words = 0;  // words of four instructions after it
  word data = 0; // after the instructions: pr1's and pr2's descriptors, a generic routine's data
};

// A 31-bit place-relative offset (R_ARM_PREL31) held in `value` at `at`: the address it
// names.
constexpr word prel31(word value, word at) noexcept {
  const auto offset = static_cast<std::int32_t>(value << 1U) >> 1; // sign-extends bit 30
  return static_cast<word>(at + static_cast<word>(offset));
}

// The aligned word at `at` in `sec`, or nullopt when it is not wholly inside.
constexpr std::optional<word> word_at(const section<word>& sec, word at) noexcept {
  const auto offset = sec.offset_of(at);
  if (!offset || (at & 3U) != 0 || sec.bytes.size() - *offset < 4) {
    return std::nullopt;
  }
  word value = 0;
  for (std::size_t i = 0; i < 4; ++i) {
    value |= static_cast<word>(sec.bytes[*offset + i]) << (8 * i);
  }
  return value;
}

namespace detail {

// The entry the index's second word `second`, at `at`, names.
constexpr std::expected<entry, error> decode(const tables& t, word fnstart, word second,
                                             word at) noexcept {
  entry e{.fnstart = fnstart};
  if (second == cant_unwind_word) {
    return e;
  }
  if ((second & 0x80000000U) != 0) {
    // Inline: a compact entry of the first model in the word itself.
    if ((second & 0x7f000000U) != 0) {
      return std::unexpected(error::malformed); // bits 30-28 are 0; only pr0 fits inline
    }
    e.kind = model::compact;
    e.ehtp = at;
    e.inline_entry = true;
    e.opcodes = at;
    e.first_bytes = 3;
    return e;
  }
  e.ehtp = prel31(second, at);
  const auto first = word_at(t.extab, e.ehtp);
  if (!first) {
    return std::unexpected(error::truncated);
  }
  if ((*first & 0x80000000U) != 0) {
    if ((*first & 0x70000000U) != 0) {
      return std::unexpected(error::malformed);
    }
    e.kind = model::compact;
    e.personality_index = static_cast<std::uint8_t>((*first >> 24) & 0x0fU);
    e.opcodes = e.ehtp;
    if (e.personality_index == 0) {
      e.first_bytes = 3;
    } else if (e.personality_index <= 2) {
      e.first_bytes = 2;
      e.more_words = static_cast<std::uint8_t>((*first >> 16) & 0xffU);
    } else {
      return std::unexpected(error::unsupported); // indices 3 to 15 are reserved (6.3)
    }
    e.data = static_cast<word>(e.ehtp + 4 + 4U * e.more_words);
  } else {
    e.kind = model::generic;
    e.personality = prel31(*first, e.ehtp);
    e.opcodes = static_cast<word>(e.ehtp + 4);
    const auto count = word_at(t.extab, e.opcodes);
    if (!count) {
      return std::unexpected(error::truncated);
    }
    e.first_bytes = 3;
    e.more_words = static_cast<std::uint8_t>(*count >> 24);
    e.data = static_cast<word>(e.opcodes + 4 + 4U * e.more_words);
  }
  // Every instruction word inside the section (the data after them is the routine's to
  // bound).
  if (e.more_words != 0 && !word_at(t.extab, static_cast<word>(e.data - 4))) {
    return std::unexpected(error::truncated);
  }
  return e;
}

} // namespace detail

// The entry of the function holding `pc` (a lookup address: a return address minus one),
// by binary search of the index: nullopt when `pc` is below the first function or the
// index is empty. The index holds no end addresses: the last entry covers everything
// after its function (the linker ends .text with an EXIDX_CANTUNWIND entry).
constexpr std::expected<std::optional<entry>, error> find_entry(const tables& t,
                                                                word pc) noexcept {
  const std::size_t size = t.exidx.bytes.size();
  if (size % 8 != 0) {
    return std::unexpected(error::malformed);
  }
  const auto start_of = [&](std::size_t i) -> std::expected<word, error> {
    const auto at = static_cast<word>(t.exidx.address + 8 * i);
    const auto first = word_at(t.exidx, at);
    if (!first) {
      return std::unexpected(error::truncated);
    }
    if ((*first & 0x80000000U) != 0) {
      return std::unexpected(error::malformed); // bit 31 of the first word is 0 (6.3)
    }
    return prel31(*first, at);
  };
  // The last entry whose function starts at or below pc: lo is one past it.
  std::size_t lo = 0;
  std::size_t hi = size / 8;
  while (lo < hi) {
    const std::size_t mid = lo + (hi - lo) / 2;
    const auto start = start_of(mid);
    if (!start) {
      return std::unexpected(start.error());
    }
    if (*start <= pc) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  if (lo == 0) {
    return std::nullopt;
  }
  const std::size_t i = lo - 1;
  const auto start = start_of(i);
  const auto at = static_cast<word>(t.exidx.address + 8 * i + 4);
  const auto second = word_at(t.exidx, at);
  if (!start || !second) {
    return std::unexpected(error::truncated);
  }
  auto e = detail::decode(t, *start, *second, at);
  if (!e) {
    return std::unexpected(e.error());
  }
  return *e;
}

// The unwinding instructions of one entry, a byte at a time, most significant byte of
// each word first (10.2). Past the last one it yields "finish" (0xb0), as the ABI says
// a stream that runs out does.
class opcode_stream {
public:
  constexpr opcode_stream(const tables& t, const entry& e) noexcept
      : sec_(e.inline_entry ? t.exidx : t.extab), next_word_(e.opcodes),
        words_left_(e.more_words + 1U), bytes_left_(0), skip_(4U - e.first_bytes) {}

  // The next byte, or nullopt when its word is outside the section.
  constexpr std::optional<std::uint8_t> next() noexcept {
    while (bytes_left_ == 0) {
      if (words_left_ == 0) {
        return std::uint8_t{0xb0};
      }
      const auto w = word_at(sec_, next_word_);
      if (!w) {
        return std::nullopt;
      }
      current_ = *w;
      next_word_ = static_cast<word>(next_word_ + 4);
      --words_left_;
      bytes_left_ = 4U - skip_;
      skip_ = 0;
    }
    --bytes_left_;
    return static_cast<std::uint8_t>(current_ >> (8 * bytes_left_));
  }
  // Whether every byte has been read (what follows is "finish").
  [[nodiscard]] constexpr bool done() const noexcept {
    return bytes_left_ == 0 && words_left_ == 0;
  }

private:
  section<word> sec_;
  word next_word_;
  unsigned words_left_; // words not yet loaded
  unsigned bytes_left_; // bytes of `current_` not yet yielded
  unsigned skip_;       // bytes of the first word before its instructions
  word current_ = 0;
};

// What unwinding one frame did beyond its registers.
struct unwound {
  // The instructions said "refuse to unwind" (10.3: 0x8000): the frame cannot be left.
  bool refused = false;
  // Floating-point registers were popped (VFP or WMMX): the unwinder does not keep them,
  // so their values are skipped, and a landing pad above would resume without them.
  bool untracked_saved = false;
};

// Pops the core registers of `mask` (bit n for rn) from the virtual stack pointer,
// lowest first; a popped r13 becomes the stack pointer after the pops, a popped r15 the
// pc (`out_pc_set`). `memory` serves the loads.
template <class Memory>
constexpr std::expected<void, error> pop_core(registers<arm>& regs, std::uint32_t mask,
                                              const Memory& memory, bool& out_pc_set) noexcept {
  word vsp = regs.value[arm::stack_pointer];
  std::optional<word> loaded_sp;
  for (std::size_t n = 0; n < 16; ++n) {
    if ((mask & (1U << n)) == 0) {
      continue;
    }
    const auto v = memory.load(vsp, 4);
    if (!v) {
      return std::unexpected(error::memory);
    }
    const auto value = static_cast<word>(*v);
    vsp = static_cast<word>(vsp + 4);
    if (n == arm::stack_pointer) {
      loaded_sp = value;
    } else if (n == arm::program_counter) {
      regs.pc = value;
      out_pc_set = true;
    } else {
      regs.value[n] = value;
    }
  }
  regs.value[arm::stack_pointer] = loaded_sp ? *loaded_sp : vsp;
  return {};
}

// Runs the unwinding instructions of `e` on `regs`, the frame's registers at its call
// site, leaving its caller's: the callee-saved registers the frame saved, the stack
// pointer above its frame and the pc it returns to (r14 when no instruction popped r15:
// "finish", 10.3). Errors: `truncated` (a word of the stream or a second byte outside
// the section), `malformed` (a spare or reserved instruction), `unsupported` (Intel
// WMMX), `memory` (a pop the policy refused). On an error `regs` is partly updated.
template <class Memory>
constexpr std::expected<unwound, error> execute(const tables& t, const entry& e,
                                                registers<arm>& regs,
                                                const Memory& memory) noexcept {
  opcode_stream ops(t, e);
  unwound out;
  bool pc_set = false;
  word& vsp = regs.value[arm::stack_pointer];
  const auto second = [&]() -> std::expected<std::uint8_t, error> {
    if (ops.done()) {
      return std::unexpected(error::truncated); // a two-byte instruction cut short
    }
    const auto b = ops.next();
    if (!b) {
      return std::unexpected(error::truncated);
    }
    return *b;
  };
  const auto pop = [&](std::uint32_t mask) -> std::expected<void, error> {
    return pop_core(regs, mask, memory, pc_set);
  };
  // `count` doubles saved by FSTMFDX (one word more than their size) or VPUSH: skipped.
  const auto skip_doubles = [&](unsigned count, bool fstmx) {
    vsp = static_cast<word>(vsp + 8 * count + (fstmx ? 4U : 0U));
    out.untracked_saved = true;
  };
  for (;;) {
    const auto b = ops.next();
    if (!b) {
      return std::unexpected(error::truncated);
    }
    const std::uint8_t op = *b;
    if ((op & 0xc0U) == 0x00) {
      vsp = static_cast<word>(vsp + ((op & 0x3fU) << 2U) + 4);
    } else if ((op & 0xc0U) == 0x40) {
      vsp = static_cast<word>(vsp - ((op & 0x3fU) << 2U) - 4);
    } else if ((op & 0xf0U) == 0x80) {
      const auto low = second();
      if (!low) {
        return std::unexpected(low.error());
      }
      const std::uint32_t mask = ((op & 0x0fU) << 8U) | *low;
      if (mask == 0) {
        out.refused = true;
        return out;
      }
      if (auto p = pop(mask << 4U); !p) { // bits 0 to 11 are r4 to r15
        return std::unexpected(p.error());
      }
    } else if ((op & 0xf0U) == 0x90) {
      const unsigned n = op & 0x0fU;
      if (n == arm::stack_pointer || n == arm::program_counter) {
        return std::unexpected(error::malformed); // reserved
      }
      vsp = regs.value[n];
    } else if ((op & 0xf0U) == 0xa0) {
      // r4 to r[4+nnn], and r14 when bit 3 is set.
      std::uint32_t mask = ((2U << (op & 0x07U)) - 1) << 4U;
      if ((op & 0x08U) != 0) {
        mask |= 1U << arm::return_address;
      }
      if (auto p = pop(mask); !p) {
        return std::unexpected(p.error());
      }
    } else if (op == 0xb0) {
      break;
    } else if (op == 0xb1) {
      const auto mask = second();
      if (!mask) {
        return std::unexpected(mask.error());
      }
      if (*mask == 0 || (*mask & 0xf0U) != 0) {
        return std::unexpected(error::malformed); // spare
      }
      if (auto p = pop(*mask); !p) {
        return std::unexpected(p.error());
      }
    } else if (op == 0xb2) {
      // vsp += 0x204 + (uleb128 << 2): at most five bytes, for a 32-bit value.
      std::uint32_t value = 0;
      for (unsigned i = 0;; ++i) {
        const auto byte = second();
        if (!byte) {
          return std::unexpected(byte.error());
        }
        if (i == 4 && (*byte & 0xf0U) != 0) {
          return std::unexpected(error::malformed); // past 32 bits
        }
        value |= static_cast<std::uint32_t>(*byte & 0x7fU) << (7 * i);
        if ((*byte & 0x80U) == 0) {
          break;
        }
        if (i == 4) {
          return std::unexpected(error::malformed);
        }
      }
      vsp = static_cast<word>(vsp + 0x204 + (value << 2U));
    } else if (op == 0xb3 || op == 0xc8 || op == 0xc9) {
      // d[ssss] to d[ssss+cccc] by FSTMFDX (0xb3) or VPUSH (0xc9); d[16+ssss] on (0xc8).
      const auto range = second();
      if (!range) {
        return std::unexpected(range.error());
      }
      const unsigned first = (*range >> 4U) + (op == 0xc8 ? 16U : 0U);
      const unsigned count = (*range & 0x0fU) + 1;
      if (first + count > (op == 0xb3 ? 16U : 32U)) {
        return std::unexpected(error::malformed);
      }
      skip_doubles(count, op == 0xb3);
    } else if ((op & 0xf8U) == 0xb8) {
      skip_doubles((op & 0x07U) + 1, true); // d8 to d[8+nnn] by FSTMFDX
    } else if ((op & 0xf8U) == 0xd0) {
      skip_doubles((op & 0x07U) + 1, false); // d8 to d[8+nnn] by VPUSH
    } else if ((op & 0xf8U) == 0xc0 && op != 0xc7) {
      return std::unexpected(error::unsupported); // Intel WMMX data registers
    } else if (op == 0xc7) {
      const auto mask = second();
      if (!mask) {
        return std::unexpected(mask.error());
      }
      return std::unexpected(*mask != 0 && (*mask & 0xf0U) == 0 ? error::unsupported
                                                                : error::malformed);
    } else {
      return std::unexpected(error::malformed); // 0xb4-0xb7, 0xca-0xcf, 0xd8-0xff: spare
    }
  }
  if (!pc_set) {
    regs.pc = regs.value[arm::return_address];
  }
  return out;
}

} // namespace vtr::unwind::ehabi
