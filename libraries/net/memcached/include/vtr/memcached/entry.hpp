// What a program gives to a cache, and what it is told of it: a key, a value, the time for which it
// is good, and whether the server has done what was asked.
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vtr/memcached/wire.hpp>
#include <vtr/time/time.hpp>

namespace vtr::memcached {

// A key, copied from any text: "session:" + id made on the spot is good, whenever the call runs.
class key_text {
public:
  template <std::convertible_to<std::string_view> Text>
  constexpr key_text(const Text& text) noexcept {
    const std::string_view from = text;
    if (!good_key(from))
      return;
    std::ranges::copy(from, letters_.data());
    size_ = static_cast<std::uint8_t>(from.size());
  }
  // Empty for a text that can be no key (good_key()).
  [[nodiscard]] constexpr std::string_view text() const noexcept {
    return {letters_.data(), size_};
  }

private:
  static_assert(most_key <= UINT8_MAX);
  std::array<char, most_key> letters_{};
  std::uint8_t size_ = 0;
};

// The bytes of a value: a text, or a span of bytes. It looks at them, and they stay until the call
// has been awaited. A std::string made on the spot does not compile: give it a name, whose life is
// then in sight.
class value_view {
public:
  template <std::convertible_to<std::string_view> Text>
  constexpr value_view(const Text& text) noexcept : text_(text) {}
  template <std::convertible_to<std::string_view> Text>
    requires(!std::is_trivially_destructible_v<Text>) // it owns what the view would look at
  value_view(const Text&& text) = delete;
  value_view(std::span<const std::byte> bytes) noexcept
      : text_(reinterpret_cast<const char*>(bytes.data()), bytes.size()) {}
  [[nodiscard]] std::span<const std::byte> bytes() const noexcept {
    return std::as_bytes(std::span(text_));
  }

private:
  std::string_view text_;
};

// For keep_time: until the server needs the room for something else.
struct until_evicted_t {};
inline constexpr until_evicted_t until_evicted{};

// How long a value is good. Said for each: there is no usual one. The server counts in seconds, so
// a part of one is a whole one, and it may be gone up to a second too early. 30 days are the most,
// and a longer time is that. No time, or less, keeps nothing: what was there is removed.
class keep_time {
public:
  constexpr keep_time(time::duration time) noexcept : time_(time) {}
  constexpr keep_time(until_evicted_t) noexcept {}
  [[nodiscard]] constexpr std::optional<time::duration> time() const noexcept { return time_; }

private:
  std::optional<time::duration> time_; // none: until evicted
};

// What `set` keeps. Each member is named, so that key and value are not taken for each other.
struct entry {
  key_text key;
  value_view value;
  keep_time keep_for;
};

// Whether what `set` or `remove` asked for is so. Unsure: the server did not say so, and what was
// there before may be there still, and be found. For a value that can be had again that is nothing
// to act on: `(void)co_await prices.set(...)`. For a sign-out it is: the session may go on.
enum class [[nodiscard]] change : std::uint8_t { done, unsure };

} // namespace vtr::memcached
