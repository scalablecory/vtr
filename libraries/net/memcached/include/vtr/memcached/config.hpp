// How a cache is reached and used, and what it did so far.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/memcached/error.hpp>
#include <vtr/time/time.hpp>

namespace vtr::memcached {

// Where a memcached is, and how long a program waits for it.
struct cache_config {
  // "host" or "host:port", copied; an IPv6 address stands in [ ]. Without a port 11211.
  std::string_view address = {};
  // What a call takes at most; then it is a miss. A memcached answers in less than a millisecond,
  // and the database that is asked instead in some, so more than this is waited for in vain. A
  // page that asks it ten times, one after the other, loses ten times this to a slow server, and
  // once to one that has stopped (cache.hpp). A server on another continent needs more.
  time::duration within = time::milliseconds(100);
  // The most bytes of a value. As the server's own usual limit, which its option -I changes.
  std::size_t largest_value = 1024 * 1024;

  // Whether the numbers make sense; the address is looked at when the cache is made.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return within > time::duration::zero() && largest_value != 0 &&
           largest_value <= std::size_t{1} << 30;
  }
};

// What a cache did so far.
struct cache_stats {
  bool connected = false;   // now, and the server has answered on this connection
  std::uint64_t opened = 0; // connections on which it did
  // Calls that had something to ask. Of them:
  std::uint64_t calls = 0;
  std::uint64_t unanswered = 0; // the server was away or late
  std::uint64_t refused = 0;    // it said no, or a value was over largest_value
  std::uint64_t overtaken = 0;  // fills of what was removed or filled meanwhile: nothing is wrong
  std::uint64_t behind = 0;     // sent while the connection still owed the answer to another one
  std::uint64_t waited = 0;     // for the connection to open
  time::duration waited_for{};  // the time of all of these together
  trouble last_trouble = trouble::none;
};

} // namespace vtr::memcached
