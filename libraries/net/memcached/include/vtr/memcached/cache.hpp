// A memcached, for a program on any net::network:
//
//   memcached::cache prices(net, {.address = "127.0.0.1:11211"});
//
//   if (const auto kept = co_await prices.get("price:" + lamp))
//     use(kept->text());
//   else
//     ... // ask who knows, and then:
//   (void)co_await prices.set({.key = "price:" + lamp, .value = line, .keep_for = 5_min});
//
//   if (co_await sessions.remove("session:" + id) == memcached::change::unsure)
//     ... // the session may be there still: say so to whom it belongs
//
// A cache may lose anything at any time, so nothing that goes wrong with the server is a failure
// of the program. A server that is away, slow or full has nothing: `get` gives none, and `set` and
// `remove` give `unsure`. The program's console is told of a server that is away, and stats()
// counts.
//
// Unsure means that what was there before may be there still, and be found later. Whoever cannot
// have that keeps the truth elsewhere and here a copy, or a version in the value, or a short
// `keep_for`. A call that gave `unsure` can also still be done a little later.
//
// Keys and values are bytes. A key has 1 to 250 of them, without blanks and control characters;
// any other throws invalid_argument (bad_key), and memcached::good_key() says it before. A call
// has its own copy of the key. The value stays until the call has been awaited.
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

#include <optional>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/memcached/config.hpp> // IWYU pragma: export
#include <vtr/memcached/detail/drive.hpp>
#include <vtr/memcached/detail/keeper.hpp>
#include <vtr/memcached/entry.hpp> // IWYU pragma: export
#include <vtr/memcached/found.hpp> // IWYU pragma: export
#include <vtr/net/network.hpp>

namespace vtr::memcached {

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
  [[nodiscard]] task<std::optional<found>> get(key_text key, io::cancel_token stop = {}) {
    return keeper_.get(key, stop);
  }
  // Puts a value under a key, in the place of one that is there. Done: the server has it, or for a
  // `keep_for` that is over, has none. A value over cache_config::largest_value is not sent: what
  // was there is removed, and this is `unsure`. Throws: invalid_argument (bad_key).
  [[nodiscard]] task<change> set(entry what, io::cancel_token stop = {}) {
    return keeper_.set(what, stop);
  }
  // Done: the server has nothing under this key now, and may have had nothing before. Throws:
  // invalid_argument (bad_key).
  [[nodiscard]] task<change> remove(key_text key, io::cancel_token stop = {}) {
    return keeper_.remove(key, stop);
  }

  [[nodiscard]] cache_stats stats() const noexcept { return keeper_.stats(); }

private:
  detail::keeper keeper_;
};

} // namespace vtr::memcached
