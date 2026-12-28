// What a function of this library reads: text or bytes, as the program has them (decision 0242
// item 5). A parameter type, not a container: it looks at the caller's bytes and must not
// outlive the call.
#pragma once

#include <concepts>
#include <cstddef>
#include <span>
#include <string_view>
#include <type_traits>

namespace vtr::crypto {

// What is text and not already a sequence of std::byte: a literal, std::string,
// std::string_view. An overload for it does not compete with one for bytes.
template <class T>
concept text = std::convertible_to<const T&, std::string_view> &&
               !std::convertible_to<const T&, std::span<const std::byte>>;

// The bytes of `words`: of a literal or another array of char, those before its first zero, or
// all when it has none. A null `const char*`, which std::getenv returns for a variable that is
// not set, is no bytes.
template <text T>
[[nodiscard]] std::span<const std::byte> bytes_of(const T& words) noexcept {
  if constexpr (std::is_array_v<T>) {
    const std::string_view all(words, std::extent_v<T>);
    return std::as_bytes(std::span(all.substr(0, all.find('\0'))));
  } else {
    if constexpr (std::is_pointer_v<T>)
      if (words == nullptr)
        return {};
    const std::string_view view = words;
    return std::as_bytes(std::span(view));
  }
}

// `bytes` as text, for example an opened box; it looks at them. Nothing checks that they are
// text.
[[nodiscard]] inline std::string_view as_text(std::span<const std::byte> bytes) noexcept {
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

// Text, or a contiguous sequence of std::byte or unsigned char. Bytes are taken whole: a literal in
// an array of unsigned char counts with its zeros, unlike one in an array of char.
class input {
public:
  constexpr input() noexcept = default;
  template <text T>
  input(const T& words) noexcept : bytes_(bytes_of(words)) {}
  template <std::convertible_to<std::span<const std::byte>> B>
    requires(!std::same_as<B, input>)
  input(const B& bytes) noexcept : bytes_(bytes) {}
  template <class B>
    requires(!std::same_as<B, input> && !text<B> &&
             !std::convertible_to<const B&, std::span<const std::byte>> &&
             std::convertible_to<const B&, std::span<const unsigned char>>)
  input(const B& bytes) noexcept : bytes_(std::as_bytes(std::span<const unsigned char>(bytes))) {}

  [[nodiscard]] constexpr std::span<const std::byte> view() const noexcept { return bytes_; }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return bytes_.size(); }

private:
  std::span<const std::byte> bytes_;
};

} // namespace vtr::crypto
