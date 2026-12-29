// What a cache gives for a key: a value with the bytes in which it came, or none, and then the
// right to put one there.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/memcached/detail/buffers.hpp>
#include <vtr/memcached/entry.hpp>

namespace vtr::memcached {

namespace detail {
class keeper;
class line;

// Where a value may be put, from the get that found none until its fill; or none. When it goes
// before it was used, the server is told, and gives the place to the next who asks.
//
// It is good on the connection on which it was given: another server, or the same one started
// again, counts its tokens anew. So that connection has a list of its places, and lets go of them
// at its end, or its cache's: a place never leads to what is gone.
class open_place : public list_hook {
public:
  open_place() noexcept = default;
  open_place(open_place&& from) noexcept { take(from); }
  open_place& operator=(open_place&& from) noexcept {
    if (this != &from) {
      give_back();
      take(from);
    }
    return *this;
  }
  ~open_place() { give_back(); }

  [[nodiscard]] line* on() const noexcept { return on_; } // null: there is nothing to fill
  // There was, and its connection has ended.
  [[nodiscard]] bool lost() const noexcept { return lost_; }
  [[nodiscard]] std::string_view key() const noexcept { return key_.text(); }
  [[nodiscard]] std::uint64_t token() const noexcept { return token_; }
  // The server has nothing to be told of it any more.
  void used() noexcept;

private:
  friend class line;
  void take(open_place& from) noexcept;
  void give_back() noexcept;

  key_text key_;
  std::uint64_t token_ = 0;
  line* on_ = nullptr; // whose list this is in
  bool lost_ = false;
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
// one there with cache::fill. When it goes unused, the next who asks has that right: so nothing is
// to be done where there is nothing to fill in. It stays on the core of its cache.
class fillable : public found {
private:
  friend class detail::keeper;
  explicit fillable(detail::held_bytes value) noexcept : found(std::move(value)) {}
  explicit fillable(detail::open_place place) noexcept
      : found(detail::held_bytes()), place_(std::move(place)) {}

  mutable detail::open_place place_; // which the first fill takes out
};

} // namespace vtr::memcached
