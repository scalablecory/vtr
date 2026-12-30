// A memcached, for a program on any net::network:
//
//   memcached::cache prices(net, {.address = "127.0.0.1:11211"});
//
//   auto price = co_await prices.get("price:" + lamp);
//   if (!price) {
//     const std::string text = ...; // ask who knows
//     (void)co_await prices.fill(price, text, 5_min);
//   }
//
// and where the price changes, first there, and then here:
//
//   (void)co_await prices.remove("price:" + lamp);
//
// So a program asks for a value, and puts one there only when there was none, with what it was
// given for that. The server keeps that place for the one who was told first, for 10 seconds or
// until what `get` gave goes unused, and a `remove` ends it. So what somebody read before a change
// is never put there after the removal that followed the change, by whatever program, on whatever
// core, and however long its fill was on its way. Whoever is told meanwhile that there is none has
// nothing to fill, and its `fill` does nothing: one call is right for all.
//
// It rests on two things. The program reads the truth after its `get`, not before. And whoever
// changes the truth calls `remove` when the change is made, not before; when that is not confirmed
// (removal::unsure), the old value may be found until its time is over. What must be gone, a
// session at a sign-out, is removed with remove_surely, which throws when it is not.
//
// A cache may lose anything at any time, so nothing else that goes wrong with the server is a
// failure of the program. A server that is away, slow or full has nothing, and keeps nothing. The
// program's console is told of a server that is away, and stats() counts.
//
// Keys and values are bytes. A key has 1 to 250 of them, without blanks and control characters;
// any other throws invalid_argument (bad_key), and memcached::good_key() says it before: ask it for
// what a stranger sent. A call has its own copy of the key. A value stays until the fill has been
// awaited.
//
// Time. A call takes 100 ms at most (cache_config::within). With a token as its last argument it
// can be stopped before, and is then as one that nobody answered. Once the server has owed an
// answer for that long and said nothing, no call waits until it says something: who asks ten times
// one after the other waits once for a server that stands still. When it has completed no answer
// for a second more its connection is ended, and another one is tried every second or two, for
// which nobody waits. One that is only slow keeps it. While its oldest answer is late, `get` and
// `find` are a miss at once, since their answers would be late too; they ask again as soon as that
// one has come. A fill and a removal are sent until it is a second later still. So a cache whose
// server is always further away than `within` hardly ever finds anything: give it more.
//
// All calls of a core share one connection, on which many are on their way at once, each answered
// by itself. The first call opens it. A cache belongs to one core. It ends before its network and
// after all calls to it, begun or not, or the program ends with a line that says so.
//
// A program starts nothing for it: the coroutine that reads and writes there runs by itself
// (vtr::start_detached), and ends when the server hangs up or the cache goes, without waiting for
// the server. So a cache can be a member of what a program keeps for each core, and goes after the
// tasks that ask it.
#pragma once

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

  // The usual way to ask: the value under a key, if the server has one and says so in time; else
  // what fill() takes, for what is found out now. When there is nothing to fill in, let it go: the
  // server is told, and the next who asks can fill. Throws: invalid_argument (bad_key).
  [[nodiscard]] task<fillable> get(key_text key, io::cancel_token stop = {}) {
    return keeper_.get(detail::keeper::inside(keeper_), key, stop);
  }
  // For what is known to the cache alone, as a session that no database has: where there is none,
  // nobody could fill it in, so no place is made for that. What is read elsewhere behind a find
  // must not be filled in: it may have changed, and been removed here, before the next get. For
  // that ask with get in the first place. Throws: invalid_argument (bad_key).
  [[nodiscard]] task<found> find(key_text key, io::cancel_token stop = {}) {
    return keeper_.find(detail::keeper::inside(keeper_), key, stop);
  }
  // Puts a value where the get that gave `none` found none. True: the server has it. False is no
  // fault: it was somebody else's to fill, or was removed or filled meanwhile, or the server did
  // not say in time that it has it. A `keep_for` that is over, a value over
  // cache_config::largest_value, one more while large ones wait to be sent already, or a `none`
  // with a value in it: it is not sent, and this is false. The right to fill is used up in any
  // case, and `none` can go at once.
  //
  // Until it is there, all who ask have none, and find out by themselves: when a thousand ask at
  // once for a price whose time is over, the database is asked a thousand times.
  [[nodiscard]] task<bool> fill(const fillable& none, value_view value, keep_time keep_for,
                                io::cancel_token stop = {}) {
    return keeper_.fill(detail::keeper::inside(keeper_), detail::keeper::given_with(none), value,
                        keep_for, stop);
  }
  // Takes away what is under a key; there may be nothing. For what may be found for a while when
  // the server does not answer, until its time is over. Throws: invalid_argument (bad_key).
  [[nodiscard]] task<removal> remove(key_text key, io::cancel_token stop = {}) {
    return keeper_.remove(detail::keeper::inside(keeper_), key, stop);
  }
  // Likewise, for what must be gone, as a session at a sign-out: behind this it is. It waits for
  // the connection, too, when the server was away before. Throws:
  // connection_failure (not_confirmed) when the server did not say so: tell whom it concerns, or
  // try again later; invalid_argument (bad_key).
  [[nodiscard]] task<void> remove_surely(key_text key) {
    return keeper_.remove_surely(detail::keeper::inside(keeper_), key);
  }

  [[nodiscard]] cache_stats stats() const noexcept { return keeper_.stats(); }

private:
  detail::keeper keeper_;
};

} // namespace vtr::memcached
