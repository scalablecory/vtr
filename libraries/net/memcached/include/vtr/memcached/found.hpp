// What a cache gives for a key: a value with the bytes in which it came, or none, and then the
// right to put one there.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/memcached/detail/buffers.hpp>
#include <vtr/memcached/entry.hpp>

namespace vtr::memcached {

namespace detail {
class keeper;

// Where a value may be put, from the get that found none until its fill. It is good on the
// connection on which it was given: another server, or the same one started again, counts anew.
struct open_place {
  key_text key;
  std::uint64_t token = 0;
  const keeper* of = nullptr; // null: there is none to fill
  std::uint64_t line = 0;     // the number of the connection
};
} // namespace detail

// What cache::find gives. True when there is a value:
//
//   const auto name = co_await sessions.find(key);
//   if (name)
//     greet(name.text());
//
// It holds the block that the value came in, 16 KiB or more, and may outlive its cache. What
// text() and bytes() give looks into it, and is good for as long as this is there: copy what
// stays longer. Both end the program when there is no value. A moved-from one has none.
class found {
public:
  [[nodiscard]] explicit operator bool() const noexcept { return value_.is_there(); }

  [[nodiscard]] std::string_view text() const& noexcept {
    const std::span<const std::byte> all = bytes();
    return {reinterpret_cast<const char*>(all.data()), all.size()};
  }
  [[nodiscard]] std::span<const std::byte> bytes() const& noexcept {
    if (!value_.is_there())
      panic("memcached: the value of a get that found none");
    return value_.bytes();
  }
  // Of one that nobody holds: they would look into nothing.
  std::string_view text() const&& = delete;
  std::span<const std::byte> bytes() const&& = delete;

private:
  friend class detail::keeper;
  friend class fillable;
  explicit found(detail::held_bytes value) noexcept : value_(std::move(value)) {}

  detail::held_bytes value_;
};

// What cache::get gives: a value, or none and then, for one of those who asked, the right to put
// one there with cache::fill.
class fillable : public found {
private:
  friend class detail::keeper;
  explicit fillable(detail::held_bytes value) noexcept : found(std::move(value)) {}
  explicit fillable(const detail::open_place& place) noexcept
      : found(detail::held_bytes()), place_(place) {}

  detail::open_place place_;
};

} // namespace vtr::memcached
