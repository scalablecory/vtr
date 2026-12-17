// A bitmap with summary levels (decision 0113 item 15): the lowest clear bit, and the next one
// from a position, in a few word reads whatever its size, so the connection slots' and
// chunks' searches do not grow with the connection limit. Level 0 holds the bits; a bit of
// level k + 1 is set while its word of level k is all ones. Bits past the size are set, so a
// search never returns one. The words are the caller's (the stack's table run); for the
// stack's slot_chunks only (slot_chunks.hpp), whose tests use it. Bodies: src/bit_tree.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::net::detail {

class bit_tree {
public:
  static constexpr std::size_t none = ~std::size_t{0}; // no clear bit
  // Levels a tree of 2^32 bits needs: 2^26, 2^20, 2^14, 2^8, 4 and 1 words.
  static constexpr unsigned max_levels = 6;

  // The words a tree of `bits` bits takes (every level's).
  static constexpr std::size_t words_for(std::size_t bits) noexcept {
    std::size_t total = 0;
    for (std::size_t words = (bits + 63) / 64;; words = (words + 63) / 64) {
      total += words;
      if (words <= 1)
        return total;
    }
  }

  bit_tree() noexcept = default;
  // Over `words` (words_for(bits) of them, outliving the tree), every bit set, or with `clear`
  // every bit under `bits` clear.
  bit_tree(std::span<std::uint64_t> words, std::size_t bits, bool clear = false) noexcept;

  [[nodiscard]] std::size_t size() const noexcept { return bits_; }
  [[nodiscard]] bool test(std::size_t i) const noexcept {
    return (words_[i / 64] >> (i % 64) & 1) != 0;
  }
  // The bits of `mask` in word `w` of level 0 (bit i is word i / 64's bit i % 64), set or
  // cleared, the levels above kept.
  void set_bits(std::size_t w, std::uint64_t mask) noexcept;
  void clear_bits(std::size_t w, std::uint64_t mask) noexcept;
  void set(std::size_t i) noexcept { set_bits(i / 64, std::uint64_t{1} << (i % 64)); }
  void clear(std::size_t i) noexcept { clear_bits(i / 64, std::uint64_t{1} << (i % 64)); }
  // The lowest clear bit at `from` or above, or `none`.
  [[nodiscard]] std::size_t next_clear(std::size_t from) const noexcept;
  [[nodiscard]] std::size_t lowest_clear() const noexcept { return next_clear(0); }

private:
  [[nodiscard]] std::uint64_t* level(unsigned k) const noexcept { return words_ + start_[k]; }

  std::uint64_t* words_ = nullptr;
  std::size_t bits_ = 0;
  std::size_t start_[max_levels]{}; // where each level's words begin
  std::size_t count_[max_levels]{}; // each level's words
  unsigned levels_ = 0;
};

} // namespace vtr::net::detail
