// A memcached, for a program on any net::network:
//
//   memcached::cache sessions(net, {.address = "127.0.0.1:11211"});
//
//   if (const auto kept = co_await sessions.get("session:4f1c"))
//     use(kept->text());
//   else
//     ... // ask who knows, and then:
//   co_await sessions.set({.key = "session:4f1c", .value = line, .keep_for = time::seconds(300)});
//
//   const bool gone = co_await sessions.remove("session:4f1c");
//
// A cache may lose anything at any time, so nothing that goes wrong with the server is a failure
// of the program. A server that is away, slow or full has nothing: `get` gives none, and `set` and
// `remove` give false. The program's console is told of a server that is away, and stats() counts.
//
// False means that what was there before may be there still, and be found later. Whoever cannot
// have that keeps a mark of its own in the value, a version or a time, or a short `keep_for`. A
// call that gave false can also still be done a little later.
//
// Keys and values are bytes. A key has 1 to 250 of them, without blanks and control characters;
// any other throws invalid_argument (bad_key), and memcached::good_key() says it before. Both stay
// until the call has been awaited; nothing of them is kept behind it.
//
// Time. A call takes one second at most (cache_config::within). With a token as its last argument
// it can be stopped before, and is then as one that nobody answered. When the server went away,
// those calls that ask it at that moment wait that long; from then on it is asked again once a
// second, and nobody waits for that.
//
// All calls of a core share one connection, on which many are on their way at once, each answered
// by itself. The first call opens it. A cache belongs to one core. It ends before its network and
// after all calls to it, or the program ends with a line that says so.
//
// A program starts nothing for it: the coroutine that reads and writes there runs by itself
// (vtr::start_detached), and ends when the server hangs up or the cache goes, without waiting for
// the server. So a cache can be a member of what a program keeps for each core, and goes after the
// tasks that ask it.
#pragma once

#include <concepts>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/memcached/config.hpp> // IWYU pragma: export
#include <vtr/memcached/detail/drive.hpp>
#include <vtr/memcached/detail/keeper.hpp>
#include <vtr/memcached/found.hpp> // IWYU pragma: export
#include <vtr/net/network.hpp>
#include <vtr/time/time.hpp>

namespace vtr::memcached {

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

// The bytes of a value: a text, or a span of bytes. It looks at them.
class value_view {
public:
  template <std::convertible_to<std::string_view> Text>
  constexpr value_view(const Text& text) noexcept : text_(text) {}
  value_view(std::span<const std::byte> bytes) noexcept
      : text_(reinterpret_cast<const char*>(bytes.data()), bytes.size()) {}
  [[nodiscard]] std::span<const std::byte> bytes() const noexcept {
    return std::as_bytes(std::span(text_));
  }

private:
  std::string_view text_;
};

// What `set` keeps. Each member is named, so that key and value are not taken for each other.
struct entry {
  std::string_view key;
  value_view value;
  keep_time keep_for;
};

// The cache; the top of this file says how it behaves.
class cache {
public:
  using lives_on_network = void; // net::needs_network

  // `net` outlives it. Asks nobody yet. Throws: invalid_argument (bad_config, bad_address).
  template <net::network Network>
  cache(Network& net, const cache_config& how) : keeper_(net.loop(), detail::calls_of(net), how) {}
  cache(const cache&) = delete;
  cache& operator=(const cache&) = delete;

  // The value under a key, if the server has one and says so in time. Throws: invalid_argument
  // (bad_key).
  [[nodiscard]] task<std::optional<found>> get(std::string_view key, io::cancel_token stop = {}) {
    return keeper_.get(key, stop);
  }
  // Puts a value under a key, in the place of one that is there. True: the server has it, or for a
  // `keep_for` that is over, has none. A value over cache_config::largest_value is not sent: what
  // was there is removed, and this is false. Throws: invalid_argument (bad_key).
  [[nodiscard]] task<bool> set(entry what, io::cancel_token stop = {}) {
    return keeper_.set(what.key, what.value.bytes(), what.keep_for.time(), stop);
  }
  // True: the server has nothing under this key now, and may have had nothing before. Throws:
  // invalid_argument (bad_key).
  [[nodiscard]] task<bool> remove(std::string_view key, io::cancel_token stop = {}) {
    return keeper_.remove(key, stop);
  }

  [[nodiscard]] cache_stats stats() const noexcept { return keeper_.stats(); }

private:
  detail::keeper keeper_;
};

} // namespace vtr::memcached
