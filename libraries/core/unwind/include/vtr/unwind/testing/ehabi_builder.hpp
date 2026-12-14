// Hand-written Arm EHABI tables for tests and the fuzz target's seeds: an .ARM.exidx
// index and its .ARM.extab entries, as a linker lays them out (IHI 0038, 6.2 and 6.3):
// each index entry's two words, the first a PREL31 offset to its function, the second
// EXIDX_CANTUNWIND, an inline compact entry, or a PREL31 offset to a table entry. Table
// entries take the compact form (pr0, or pr1 and pr2 with their word count) or GCC's
// generic layout (the routine, a word counting the instruction words, the instructions,
// then the routine's data). Hosted only (it allocates).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include <vtr/unwind/ehabi.hpp>

namespace vtr::unwind::testing::ehabi_tables {

using word = vtr::unwind::ehabi::word;

// One function's entry, as the test wants it encoded.
struct function_entry {
  // Where the entry goes: the index word alone, or a table entry of either model.
  enum class form : std::uint8_t { cant_unwind, inline_pr0, compact, generic };
  word start = 0;
  form how = form::inline_pr0;
  std::vector<std::uint8_t> opcodes; // the unwinding instructions, "finish" pads them
  std::uint8_t index = 0;            // compact: 0, 1 or 2
  word personality = 0;              // generic: the routine's address
  std::vector<word> data;            // after the instructions: descriptors or an LSDA
};

// The entries, each form's fields set.
inline function_entry cant_unwind(word start) {
  return {.start = start,
          .how = function_entry::form::cant_unwind,
          .opcodes = {},
          .index = 0,
          .personality = 0,
          .data = {}};
}
inline function_entry inline_pr0(word start, std::vector<std::uint8_t> opcodes) {
  return {.start = start,
          .how = function_entry::form::inline_pr0,
          .opcodes = std::move(opcodes),
          .index = 0,
          .personality = 0,
          .data = {}};
}
inline function_entry compact(word start, std::uint8_t index, std::vector<std::uint8_t> opcodes,
                              std::vector<word> data = {}) {
  return {.start = start,
          .how = function_entry::form::compact,
          .opcodes = std::move(opcodes),
          .index = index,
          .personality = 0,
          .data = std::move(data)};
}
inline function_entry generic(word start, word personality, std::vector<std::uint8_t> opcodes,
                              std::vector<word> data = {}) {
  return {.start = start,
          .how = function_entry::form::generic,
          .opcodes = std::move(opcodes),
          .index = 0,
          .personality = personality,
          .data = std::move(data)};
}

// PREL31 of `target` placed at `place`.
constexpr word prel31_to(word target, word place) noexcept {
  return static_cast<word>(target - place) & 0x7fffffffU;
}

// The words holding `opcodes` when the first word has room for `first` of them, a top
// byte per earlier byte (index and count, set by the caller), padded with "finish".
inline std::vector<word> pack(const std::vector<std::uint8_t>& opcodes, std::size_t first) {
  std::vector<std::uint8_t> bytes(4 - first, 0);
  bytes.insert(bytes.end(), opcodes.begin(), opcodes.end());
  while (bytes.size() % 4 != 0 || bytes.size() < 4) {
    bytes.push_back(0xb0);
  }
  std::vector<word> out;
  for (std::size_t i = 0; i < bytes.size(); i += 4) {
    out.push_back(static_cast<word>(bytes[i]) << 24 | static_cast<word>(bytes[i + 1]) << 16 |
                  static_cast<word>(bytes[i + 2]) << 8 | bytes[i + 3]);
  }
  return out;
}

// An index and table at the addresses given, with their bytes.
class image {
public:
  image(word exidx_address, word extab_address)
      : exidx_address_(exidx_address), extab_address_(extab_address) {}

  // Appends `fn`'s entry (in the order given: the index is sorted by the caller).
  image& add(const function_entry& fn) {
    const auto entry_at = static_cast<word>(exidx_address_ + exidx_.size() * 4);
    exidx_.push_back(prel31_to(fn.start, entry_at));
    const auto second_at = static_cast<word>(entry_at + 4);
    switch (fn.how) {
    case function_entry::form::cant_unwind:
      exidx_.push_back(vtr::unwind::ehabi::cant_unwind_word);
      return *this;
    case function_entry::form::inline_pr0:
      exidx_.push_back(0x80000000U | (pack(fn.opcodes, 3).front() & 0x00ffffffU));
      return *this;
    default:
      break;
    }
    const auto table_at = static_cast<word>(extab_address_ + extab_.size() * 4);
    exidx_.push_back(prel31_to(table_at, second_at));
    if (fn.how == function_entry::form::compact) {
      auto words = pack(fn.opcodes, fn.index == 0 ? 3 : 2);
      words.front() |= 0x80000000U | static_cast<word>(fn.index) << 24;
      if (fn.index != 0) {
        words.front() |= static_cast<word>(words.size() - 1) << 16;
      }
      extab_.insert(extab_.end(), words.begin(), words.end());
    } else {
      extab_.push_back(prel31_to(fn.personality, table_at));
      auto words = pack(fn.opcodes, 3);
      words.front() |= static_cast<word>(words.size() - 1) << 24;
      extab_.insert(extab_.end(), words.begin(), words.end());
    }
    extab_.insert(extab_.end(), fn.data.begin(), fn.data.end());
    return *this;
  }
  // A raw word at the end of the index or the table (for malformed cases).
  image& raw_exidx(word value) {
    exidx_.push_back(value);
    return *this;
  }
  image& raw_extab(word value) {
    extab_.push_back(value);
    return *this;
  }
  [[nodiscard]] word extab_end() const {
    return static_cast<word>(extab_address_ + extab_.size() * 4);
  }

  // The bytes, little-endian, valid while the image is.
  [[nodiscard]] vtr::unwind::ehabi::tables tables() {
    exidx_bytes_ = to_bytes(exidx_);
    extab_bytes_ = to_bytes(extab_);
    return {.exidx = {std::span<const std::byte>(exidx_bytes_), exidx_address_},
            .extab = {std::span<const std::byte>(extab_bytes_), extab_address_}};
  }
  [[nodiscard]] const std::vector<word>& exidx_words() const { return exidx_; }
  [[nodiscard]] const std::vector<word>& extab_words() const { return extab_; }

private:
  static std::vector<std::byte> to_bytes(const std::vector<word>& words) {
    std::vector<std::byte> out;
    for (const word w : words) {
      for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<std::byte>(w >> (8 * i)));
      }
    }
    return out;
  }

  word exidx_address_;
  word extab_address_;
  std::vector<word> exidx_;
  std::vector<word> extab_;
  std::vector<std::byte> exidx_bytes_;
  std::vector<std::byte> extab_bytes_;
};

} // namespace vtr::unwind::testing::ehabi_tables
