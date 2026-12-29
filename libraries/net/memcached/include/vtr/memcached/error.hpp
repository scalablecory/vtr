// What is thrown: as vtr::invalid_argument what a program does wrong with its cache, and as
// vtr::connection_failure a removal that had to happen (cache::remove_surely) and was not
// confirmed. All else that goes wrong with the server is a value (cache.hpp): cache_stats counts
// it, and `trouble` says why.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::memcached {

// Each has its text below.
enum class error : std::uint8_t { bad_config, bad_address, bad_key, not_confirmed };

constexpr error_list<error, 4> errors_of(error) noexcept {
  using enum error;
  return {"memcached",
          {{bad_config, "a cache needs time for its answers, and a largest value of 1 byte to "
                        "1 GiB"},
           {bad_address, "that is not a cache's address: host, or host:port, with an IPv6 address "
                         "in [ ]"},
           {bad_key, "a key has 1 to 250 bytes, without blanks and control characters: "
                     "memcached::good_key() says whether a text can be one"},
           {not_confirmed, "the cache has not confirmed that an entry is gone: it may still be "
                           "found there"}}};
}
constexpr errc to_errc(error code) noexcept {
  return code == error::not_confirmed ? errc::timed_out : errc::invalid_argument;
}

// Why the last connection ended, or was none.
enum class trouble : std::uint8_t {
  none,
  nobody_answers, // there is no way to the server, or it takes no connection
  silent,         // for a second longer than a call waits
  hung_up,        // as when it is started again
  crowded,        // it takes no more connections
  not_understood, // it is no memcached, or one before version 1.6
  no_memory,      // in this program
};
// Its text, for a log.
const char* describe(trouble what) noexcept;

} // namespace vtr::memcached
