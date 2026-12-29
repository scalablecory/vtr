// The datagrams that wait at a UDP socket, by recvmmsg(2) and without the ring: the
// receive_waiting of the UDP sockets (io::waiting_datagram_socket has the contract).
#pragma once

#include <cstddef>
#include <span>
#include <vtr/io/waiting.hpp>

namespace vtr::uring::detail {

// From an AF_INET socket.
std::size_t take_waiting(int fd, std::span<io::waiting_datagram<io::ipv4_endpoint>> into) noexcept;
// From a socket of either family; an IPv4 sender's address is mapped (::ffff:a.b.c.d).
std::size_t take_waiting(int fd, std::span<io::waiting_datagram<io::ipv6_endpoint>> into) noexcept;

} // namespace vtr::uring::detail
