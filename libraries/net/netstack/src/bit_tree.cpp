// detail::bit_tree's bodies (bit_tree.hpp): one copy an image, called from the connection
// slots' take, release and trim.
#include <bit>
#include <vtr/net/detail/bit_tree.hpp>

namespace vtr::net::detail {

bit_tree::bit_tree(std::span<std::uint64_t> words, std::size_t bits, bool clear) noexcept
    : words_(words.data()), bits_(bits) {
  std::size_t at = 0;
  for (std::size_t n = (bits + 63) / 64;; n = (n + 63) / 64) {
    start_[levels_] = at;
    count_[levels_] = n;
    at += n;
    ++levels_;
    if (n <= 1)
      break;
  }
  for (auto& word : words)
    word = ~std::uint64_t{0};
  if (clear)
    for (std::size_t w = 0; w < count_[0]; ++w)
      clear_bits(w, w + 1 < count_[0] || bits % 64 == 0 ? ~std::uint64_t{0}
                                                        : (std::uint64_t{1} << (bits % 64)) - 1);
}

void bit_tree::set_bits(std::size_t w, std::uint64_t mask) noexcept {
  for (unsigned k = 0; k < levels_; ++k) {
    std::uint64_t& word = level(k)[w];
    const bool was_full = word == ~std::uint64_t{0};
    word |= mask;
    if (was_full || word != ~std::uint64_t{0})
      return; // the level above does not change
    mask = std::uint64_t{1} << (w % 64);
    w /= 64;
  }
}

void bit_tree::clear_bits(std::size_t w, std::uint64_t mask) noexcept {
  for (unsigned k = 0; k < levels_; ++k) {
    std::uint64_t& word = level(k)[w];
    const bool was_full = word == ~std::uint64_t{0};
    word &= ~mask;
    if (!was_full || mask == 0)
      return; // the level above already shows a clear bit here
    mask = std::uint64_t{1} << (w % 64);
    w /= 64;
  }
}

std::size_t bit_tree::next_clear(std::size_t from) const noexcept {
  if (from >= bits_)
    return none;
  // Up: the first level whose word holding `from` has a clear bit at or after it.
  std::size_t at = from;
  unsigned k = 0;
  for (;; ++k) {
    if (k == levels_ || at / 64 >= count_[k])
      return none;
    const std::uint64_t below = (std::uint64_t{1} << (at % 64)) - 1;
    const std::uint64_t word = level(k)[at / 64] | below;
    if (word != ~std::uint64_t{0}) {
      at = at / 64 * 64 + static_cast<unsigned>(std::countr_one(word));
      break;
    }
    at = at / 64 + 1; // the next word, at the level above
  }
  // Down: the lowest clear bit of each word below, whose summary bit was clear.
  for (; k > 0; --k)
    at = at * 64 + static_cast<unsigned>(std::countr_one(level(k - 1)[at]));
  return at;
}

} // namespace vtr::net::detail
