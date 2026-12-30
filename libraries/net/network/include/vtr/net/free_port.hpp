// A listener at any free port, whose number UDP has free too: a server over HTTP/3 has a UDP
// socket at the number of its listener. A system asked for "any port" of TCP looks at TCP alone,
// and hands the numbers out in order: Windows keeps whole blocks back for UDP, each of which every
// program that listens then meets a hundred times in a row; on every system another program's
// socket may have the number.
#pragma once

#include <vtr/core/failure.hpp>
#include <vtr/io/address.hpp>

namespace vtr::net {

// Of so many numbers that UDP has free the first that TCP has too is taken.
inline constexpr int free_port_tries = 8;

// What `listen(at)` returns. For port 0, `at` has a number that UDP had free: `hold(at)` is a UDP
// socket at any port of that address, kept meanwhile; its port() is the number, 0 when it got none.
// When there is none, or TCP has none of free_port_tries, it is what `listen` gets for port 0, so
// that a program without UDP is no worse off. Throws: as `listen`.
template <class Hold, class Listen>
auto listen_at_free_port(const io::ipv6_endpoint& at, Hold hold, Listen listen) {
  if (at.port() == 0) {
    for (int tries = 0; tries < free_port_tries; ++tries) {
      const auto held = hold(at);
      if (held.port() == 0)
        break;
      try {
        return listen(io::ipv6_endpoint(at.address(), held.port()));
      } catch (const state_conflict&) { // TCP has it in use, or keeps it back: another number
      }
    }
  }
  return listen(at);
}

} // namespace vtr::net
