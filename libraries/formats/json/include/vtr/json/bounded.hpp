// A fixed-capacity array with a count: what a described type (fields.hpp) holds where JSON
// has an array or a string whose length the peer chooses (decision 0108 item 1).
//
// `bounded<T, N>` holds at most `N` elements of `T` in place (no allocation; its size is
// `N` elements and a count). Read from JSON, an array or string longer than `N` is refused
// (`error::too_long`), never truncated. `bounded<char, N>` is text: `view()` gives it as a
// `std::string_view`, and a string literal of at most `N` characters initializes it.
#pragma once

#include <concepts>
#include <cstddef>
#include <span>
#include <string_view>
#include <vtr/core/panic.hpp>

namespace vtr::json {

// At most `N` elements of `T` and how many there are; `T` is default-constructible.
template <class T, std::size_t N>
class bounded {
  static_assert(N > 0, "json::bounded: a capacity of at least 1");

public:
  using value_type = T;
  static constexpr std::size_t capacity = N;

  constexpr bounded() noexcept = default;

  // Text from a string literal of at most `N` characters (a compile error past that).
  template <std::size_t M>
    requires std::same_as<T, char>
  constexpr bounded(const char (&text)[M]) noexcept // NOLINT(google-explicit-constructor)
      : count_(M - 1) {
    static_assert(M - 1 <= N, "json::bounded: the literal is longer than the capacity");
    for (std::size_t i = 0; i + 1 < M; ++i)
      items_[i] = text[i];
  }

  [[nodiscard]] constexpr std::size_t size() const noexcept { return count_; }
  [[nodiscard]] constexpr bool empty() const noexcept { return count_ == 0; }
  [[nodiscard]] constexpr bool full() const noexcept { return count_ == N; }
  [[nodiscard]] constexpr const T* data() const noexcept { return items_; }
  [[nodiscard]] constexpr T* data() noexcept { return items_; }
  [[nodiscard]] constexpr const T* begin() const noexcept { return items_; }
  [[nodiscard]] constexpr const T* end() const noexcept { return items_ + count_; }
  [[nodiscard]] constexpr T* begin() noexcept { return items_; }
  [[nodiscard]] constexpr T* end() noexcept { return items_ + count_; }
  // Element `i`, which is below size() (asserted).
  [[nodiscard]] constexpr const T& operator[](std::size_t i) const noexcept {
    VTR_ASSERT(i < count_);
    return items_[i];
  }
  [[nodiscard]] constexpr T& operator[](std::size_t i) noexcept {
    VTR_ASSERT(i < count_);
    return items_[i];
  }
  // The elements held.
  [[nodiscard]] constexpr std::span<const T> span() const noexcept { return {items_, count_}; }
  // The text held (for `char` only).
  [[nodiscard]] constexpr std::string_view view() const noexcept
    requires std::same_as<T, char>
  {
    return {items_, count_};
  }

  // Appends `value`; false (and nothing changed) when full.
  constexpr bool push_back(const T& value) noexcept {
    if (count_ == N)
      return false;
    items_[count_++] = value;
    return true;
  }
  // Replaces the text with `text`; false (and nothing changed) when it is longer than `N`.
  constexpr bool assign(std::string_view text) noexcept
    requires std::same_as<T, char>
  {
    if (text.size() > N)
      return false;
    for (std::size_t i = 0; i < text.size(); ++i)
      items_[i] = text[i];
    count_ = text.size();
    return true;
  }
  constexpr void clear() noexcept { count_ = 0; }

  // The whole storage, all `N` elements, for a writer that fills it in place and then
  // calls resize() (the JSON reader decodes a string into it).
  [[nodiscard]] constexpr std::span<T, N> storage() noexcept { return std::span<T, N>(items_); }
  // Sets the count to `n` (at most `N`, asserted); elements past the old count are reset
  // to `T{}` unless `keep` (the storage() writer already wrote them).
  constexpr void resize(std::size_t n, bool keep = false) noexcept {
    VTR_ASSERT(n <= N);
    if (!keep)
      for (std::size_t i = count_; i < n; ++i)
        items_[i] = T{};
    count_ = n;
  }

  // Equal sizes and equal elements.
  [[nodiscard]] friend constexpr bool operator==(const bounded& a, const bounded& b) noexcept
    requires std::equality_comparable<T>
  {
    if (a.count_ != b.count_)
      return false;
    for (std::size_t i = 0; i < a.count_; ++i)
      if (!(a.items_[i] == b.items_[i]))
        return false;
    return true;
  }

private:
  T items_[N]{};          // items_[0, count_) are the elements; the rest are spare
  std::size_t count_ = 0; // how many are held; changed by every mutator
};

} // namespace vtr::json
