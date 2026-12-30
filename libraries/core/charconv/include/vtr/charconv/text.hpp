// `text<N>`: the characters of a number, in an object that holds them. `digits`
// (integer.hpp), `hex` (hex.hpp), `fixed` and `shortest` (floating.hpp) return one, with
// room for every value that they take:
//
//   std::puts(cc::fixed(sum, 2).c_str());
//
// `c_str()` and a `std::string_view` of it last as long as the object: a call's argument to
// the end of the call, a named one to the end of its block. Clang warns of a view that is
// kept from an object that is gone.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>

#if defined(__clang__)
#define VTR_CHARCONV_IN_OBJECT [[clang::lifetimebound]]
#else
#define VTR_CHARCONV_IN_OBJECT
#endif

namespace vtr::charconv {

// Up to N characters and a zero byte after them.
template <std::size_t N>
class text {
  static_assert(N <= 255, "a text of one number has at most 255 characters");

public:
  static constexpr std::size_t capacity = N;

  // An empty one, for a member that gets its number later.
  constexpr text() noexcept : text([](std::span<char, N>) { return std::size_t{0}; }) {}
  // For a library with a kind of number of its own: `write` gets room for N characters and
  // returns how many it wrote.
  template <class Write>
    requires std::is_invocable_r_v<std::size_t, Write&, std::span<char, N>>
  constexpr explicit text(Write write) noexcept {
    if consteval { // a constant has no byte that was never written
      for (char& c : chars_)
        c = '\0';
    }
    size_ = static_cast<std::uint8_t>(write(std::span<char, N>(chars_, N)));
    chars_[size_] = '\0';
  }

  [[nodiscard]] constexpr const char* c_str() const noexcept VTR_CHARCONV_IN_OBJECT {
    return chars_;
  }
  [[nodiscard]] constexpr std::string_view view() const noexcept VTR_CHARCONV_IN_OBJECT {
    return {chars_, size_};
  }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return size_; }
  constexpr operator std::string_view() const noexcept VTR_CHARCONV_IN_OBJECT { // NOLINT
    return view();
  }

private:
  char chars_[N + 1];
  std::uint8_t size_;
};

// Texts are equal when their characters are, whatever they have room for.
template <std::size_t N, std::size_t M>
constexpr bool operator==(const text<N>& a, const text<M>& b) noexcept {
  return a.view() == b.view();
}
template <std::size_t N>
constexpr bool operator==(const text<N>& a, std::string_view b) noexcept {
  return a.view() == b;
}

// Into a stream (`std::cout << cc::fixed(sum, 2)`), or whatever else takes a string_view so.
template <class Out, std::size_t N>
  requires requires(Out& out, std::string_view chars) { out << chars; }
decltype(auto) operator<<(Out& out, const text<N>& number) {
  return out << number.view();
}

} // namespace vtr::charconv

#undef VTR_CHARCONV_IN_OBJECT
