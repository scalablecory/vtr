// memcached's meta commands as bytes, and its answers back, without I/O: for a program that has a
// stream of its own, or that is a memcached. Everyone else uses vtr/memcached/cache.hpp.
//
//   std::array<char, memcached::most_command> room;
//   const std::string_view head = memcached::write_head({.what = command::kind::get, .key = key,
//                                                        .number = 7}, room);
//   ... // send it; behind the head of a set go its value and "\r\n"
//   const answer first = memcached::read_answer(received, most_value);
//   if (first.what == answer::kind::more)
//     ... // read on, and look again
//
// The answers come in the order of the commands. Each carries the number of its command, but for
// `missing`, `alive` and `refused`.
//
// Version 1.6 of memcached has these commands; an older one answers `broken`.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace vtr::memcached {

inline constexpr std::size_t most_key = 250;
// Room for any command's head.
inline constexpr std::size_t most_command = most_key + 64;
// The longest first line of an answer that is read.
inline constexpr std::size_t most_line = 2048;
// The longest time that an entry can have. The protocol takes a larger number for a date.
inline constexpr std::uint32_t most_seconds = 30 * 24 * 3600;

// Whether it can be the key of an entry: 1 to 250 bytes, without blanks and control characters.
// With those a key would be more than one word of the command, or a second command.
constexpr bool good_key(std::string_view key) noexcept {
  return !key.empty() && key.size() <= most_key && std::ranges::none_of(key, [](char each) {
    const auto byte = static_cast<unsigned char>(each);
    return byte <= 0x20 || byte == 0x7f;
  });
}

// What a client asks.
struct command {
  // Which of memcached's commands it is.
  enum class kind : std::uint8_t {
    get,
    set,
    remove,
    alive, // asks for nothing but an answer
  };
  kind what = kind::alive;
  std::string_view key = {};    // a good_key; of all but `alive`
  std::uint32_t number = 0;     // comes back in the answer
  std::uint32_t value_size = 0; // of a set
  std::uint32_t seconds = 0;    // that a set keeps it, at most most_seconds; 0: until evicted
};

// Writes a command, for a set all but the value and the two bytes "\r\n" behind it.
std::string_view write_head(const command& what, std::span<char, most_command> room) noexcept;

// What the server says to one command.
struct answer {
  // What it means for that command, or that it is not there or none.
  enum class kind : std::uint8_t {
    more,      // it is not all there yet
    value,     // of a get
    too_large, // of a get: a value over the most
    done,      // a set, or a remove
    missing,   // of a get: there is none
    not_found, // of a remove
    not_kept,  // of a set
    alive,
    refused, // whatever it was: the server has no memory, or not for a value of that size
    broken,  // no answer that this knows: what comes behind it cannot be told apart
  };
  kind what = kind::more;
  // Of all of it; of `more` how much it will be, or 0 while that is not known. Of `too_large` it
  // counts bytes that are not there yet.
  std::uint64_t size = 0;
  std::optional<std::uint32_t> number = {};
  std::span<const std::byte> value = {}; // in the bytes that were read
};

// The first answer in `bytes`.
answer read_answer(std::span<const std::byte> bytes, std::size_t most_value) noexcept;

} // namespace vtr::memcached
