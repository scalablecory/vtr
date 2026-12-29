// How much a UDP socket holds of what arrives while its program is busy. A server has one
// socket for all its clients, and what finds no room there is lost without a word.
#pragma once

#include <cstddef>
#include <span>
#include <string_view>

namespace vtr::uring {

// Asks the kernel to hold `bytes` of waiting datagrams on the open UDP socket `fd` (SO_RCVBUF).
// The kernel cuts the request to net.core.rmem_max and does not say so. Where the socket holds
// more than that already, it keeps what it has: the request is tried on a socket of its own
// first. When the socket then holds less than `bytes`, this returns a line for the person who
// runs the program, in `room` (cut where that is short), with what it holds and the setting.
// Empty: it holds `bytes`, or cannot be asked.
//
// The kernel counts its own record of each datagram too, by doubling the number: one of 1,200
// octets takes about 2,300 of twice `bytes`.
[[nodiscard]] std::string_view hold_datagrams(int fd, std::size_t bytes,
                                              std::span<char> room) noexcept;

} // namespace vtr::uring
