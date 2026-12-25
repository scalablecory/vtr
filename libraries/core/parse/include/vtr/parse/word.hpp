// A short word put together from the parts that a parser's `until` gives, since a cut may go
// through it:
//
//   vtr::parse::word<24> number_;
//   ...
//   if (const auto part = text.until(not_digit); !part.empty())
//     return number_.add(part) ? decision::next : decision::failed; // longer than 24
#pragma once

#include <cstddef>
#include <cstring>
#include <span>
#include <string_view>

namespace vtr::parse {

// At most Most characters, held in the object.
template <std::size_t Most>
  requires(Most > 0)
class word {
public:
  // Puts `part` at the end. False when the word would be longer than Most: it stays as it was.
  [[nodiscard]] bool add(std::span<const char> part) noexcept {
    if (part.size() > Most - size_)
      return false;
    if (!part.empty())
      std::memcpy(chars_ + size_, part.data(), part.size());
    size_ += part.size();
    return true;
  }
  void clear() noexcept { size_ = 0; }

  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  // The characters, until the next add() or clear().
  [[nodiscard]] std::string_view view() const noexcept { return {chars_, size_}; }
  operator std::string_view() const noexcept { return view(); }

private:
  char chars_[Most];
  std::size_t size_ = 0; // of chars_, set
};

} // namespace vtr::parse
