// The Arm EHABI's unwind tables ("Exception Handling ABI for the Arm Architecture", IHI
// 0038): the .ARM.exidx index search (section 6) and the entry an index word names (6.3;
// the compact model's three personality routines, 6.3 and 9.2; the generic model's
// routine and its data). The unwinding instructions an entry holds are run by
// ehabi_instructions.hpp.
//
// Portable: the tables are `section`s at their image addresses, so everything is tested
// on any host. Every read of a table is bounded by its section: a corrupt index or entry
// is an `error`, never a read outside it.
//
// The generic model's data follows GCC's and Clang's layout (the ABI leaves it to the
// routine): after the routine's word, one word whose top byte counts the words of
// unwinding instructions after it and whose low three bytes are the first three
// instructions; then those words; then the routine's own data (the C++ LSDA).
#pragma once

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
  bool inline_entry = false;    // pr_cache.additional's bit 0
  word opcodes = 0;             // the word holding the first unwinding instructions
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
constexpr std::expected<entry, error> decode(const tables& tabs, word fnstart, word second,
                                             word at) noexcept {
  entry out{.fnstart = fnstart};
  if (second == cant_unwind_word) {
    return out;
  }
  if ((second & 0x80000000U) != 0) {
    // Inline: a compact entry of the first model in the word itself.
    if ((second & 0x7f000000U) != 0) {
      return std::unexpected(error::malformed); // bits 30-28 are 0; only pr0 fits inline
    }
    out.kind = model::compact;
    out.ehtp = at;
    out.inline_entry = true;
    out.opcodes = at;
    out.first_bytes = 3;
    return out;
  }
  out.ehtp = prel31(second, at);
  const auto first = word_at(tabs.extab, out.ehtp);
  if (!first) {
    return std::unexpected(error::truncated);
  }
  if ((*first & 0x80000000U) != 0) {
    if ((*first & 0x70000000U) != 0) {
      return std::unexpected(error::malformed);
    }
    out.kind = model::compact;
    out.personality_index = static_cast<std::uint8_t>((*first >> 24) & 0x0fU);
    out.opcodes = out.ehtp;
    if (out.personality_index == 0) {
      out.first_bytes = 3;
    } else if (out.personality_index <= 2) {
      out.first_bytes = 2;
      out.more_words = static_cast<std::uint8_t>((*first >> 16) & 0xffU);
    } else {
      return std::unexpected(error::unsupported); // indices 3 to 15 are reserved (6.3)
    }
    out.data = static_cast<word>(out.ehtp + 4 + 4U * out.more_words);
  } else {
    out.kind = model::generic;
    out.personality = prel31(*first, out.ehtp);
    out.opcodes = static_cast<word>(out.ehtp + 4);
    const auto count = word_at(tabs.extab, out.opcodes);
    if (!count) {
      return std::unexpected(error::truncated);
    }
    out.first_bytes = 3;
    out.more_words = static_cast<std::uint8_t>(*count >> 24);
    out.data = static_cast<word>(out.opcodes + 4 + 4U * out.more_words);
  }
  // Every instruction word inside the section (the data after them is the routine's to
  // bound).
  if (out.more_words != 0 && !word_at(tabs.extab, static_cast<word>(out.data - 4))) {
    return std::unexpected(error::truncated);
  }
  return out;
}

} // namespace detail

// The entry of the function holding `pc` (a lookup address: a return address minus one),
// by binary search of the index: nullopt when `pc` is below the first function or the
// index is empty. The index holds no end addresses: the last entry covers everything
// after its function (the linker ends .text with an EXIDX_CANTUNWIND entry).
constexpr std::expected<std::optional<entry>, error> find_entry(const tables& tabs,
                                                                word pc) noexcept {
  const std::size_t size = tabs.exidx.bytes.size();
  if (size % 8 != 0) {
    return std::unexpected(error::malformed);
  }
  const auto start_of = [&](std::size_t i) -> std::expected<word, error> {
    const auto at = static_cast<word>(tabs.exidx.address + 8 * i);
    const auto first = word_at(tabs.exidx, at);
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
  const auto at = static_cast<word>(tabs.exidx.address + 8 * i + 4);
  const auto second = word_at(tabs.exidx, at);
  if (!start || !second) {
    return std::unexpected(error::truncated);
  }
  auto decoded = detail::decode(tabs, *start, *second, at);
  if (!decoded) {
    return std::unexpected(decoded.error());
  }
  return *decoded;
}

} // namespace vtr::unwind::ehabi
