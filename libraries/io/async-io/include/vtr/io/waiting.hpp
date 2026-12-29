// What a datagram socket already has, taken at once: many datagrams for one call, and no wait.
// For a server with one socket for all its clients. While it works, the system holds what comes
// in a buffer of a fixed size and loses the rest without a word.
#pragma once

#include <concepts>
#include <cstddef>
#include <span>
#include <vtr/io/address.hpp>

namespace vtr::io {

// Room for one datagram, and what came into it.
template <endpoint E = ipv4_endpoint>
struct waiting_datagram {
  std::span<std::byte> room; // the caller's, which stays its own
  std::size_t size = 0;      // the octets in `room`
  E source{};
  bool truncated = false; // the datagram was larger than `room`
};

// A datagram socket that hands out what waits.
//  receive_waiting(into): fills `into` from its front with the datagrams that are there now, the
//    oldest first, and returns how many; fewer than asked for: no more were there. It never
//    waits and never throws. None on a closed socket, and none when the system reports an
//    error: the next receive_from says what is wrong, but for an ICMP report, which is over
//    then. No receive_from may be in flight on the socket.
template <class D>
concept waiting_datagram_socket =
    requires(D& socket, std::span<waiting_datagram<typename D::endpoint_type>> into) {
      { socket.receive_waiting(into) } noexcept -> std::same_as<std::size_t>;
    };

} // namespace vtr::io
