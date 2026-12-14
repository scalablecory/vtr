// The Arm EHABI's frame unwinding instructions ("Exception Handling ABI for the Arm
// Architecture", IHI 0038, section 10.3): the byte stream of one index or table entry
// (ehabi.hpp) and its interpreter over the virtual register set (7.5, its core class).
//
// Portable, as ehabi.hpp: the stream is read from its `section` and every stack load goes
// through the memory policy (encoding.hpp), so a corrupt stream is an `error`, never a
// read outside them. A stream is at most 1,022 bytes (two, then 255 words of four), so
// the interpreter is bounded by its input.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>

#include <vtr/unwind/arch.hpp>
#include <vtr/unwind/ehabi.hpp>
#include <vtr/unwind/encoding.hpp>

namespace vtr::unwind::ehabi {

// The unwinding instructions of one entry, a byte at a time, most significant byte of
// each word first (10.2). Past the last one it yields "finish" (0xb0), as the ABI says
// a stream that runs out does.
class opcode_stream {
public:
  constexpr opcode_stream(const tables& tabs, const entry& frame_entry) noexcept
      : sec_(frame_entry.inline_entry ? tabs.exidx : tabs.extab), next_word_(frame_entry.opcodes),
        words_left_(frame_entry.more_words + 1U), bytes_left_(0),
        skip_(4U - frame_entry.first_bytes) {}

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

// Runs the unwinding instructions of `frame_entry` on `regs`, the frame's registers at
// its call site, leaving its caller's: the callee-saved registers the frame saved, the stack
// pointer above its frame and the pc it returns to (r14 when no instruction popped r15:
// "finish", 10.3). Errors: `truncated` (a word of the stream or a second byte outside
// the section), `malformed` (a spare or reserved instruction), `unsupported` (Intel
// WMMX), `memory` (a pop the policy refused). On an error `regs` is partly updated.
template <class Memory>
constexpr std::expected<unwound, error> execute(const tables& tabs, const entry& frame_entry,
                                                registers<arm>& regs,
                                                const Memory& memory) noexcept {
  opcode_stream ops(tabs, frame_entry);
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
          return std::unexpected(error::malformed); // past 32 bits, or a sixth byte
        }
        value |= static_cast<std::uint32_t>(*byte & 0x7fU) << (7 * i);
        if ((*byte & 0x80U) == 0) {
          break;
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
