// A datagram socket that can be told never to cut a datagram into fragments. Who looks for the
// largest datagram that a path takes needs it (RFC 9000 14, RFC 8899 3): in fragments a datagram
// that is too large arrives, and proves nothing.
#pragma once

#include <concepts>
#include <vtr/io/concepts.hpp>

namespace vtr::io {

// never_fragment(): from now on each datagram goes whole, with IPv4's DF bit, or not at all. One
// that the local link doesn't take is refused (message_too_long); one that is too large further on
// is lost. What ICMP says of a path's size changes neither, since anybody can write such a message
// (RFC 8899 4.5). False: the system can't promise it for all that the socket sends to.
//
// A wrapper of a socket passes it on, or doesn't have it: then nobody asks for larger datagrams.
template <class D>
concept whole_datagram_socket = datagram_socket<D> && requires(D& socket) {
  { socket.never_fragment() } noexcept -> std::same_as<bool>;
};

} // namespace vtr::io
