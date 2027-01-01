// A UDP socket whose datagrams go whole or not at all: io::whole_datagram_socket's
// never_fragment() for this library's sockets and for those that others make on a descriptor.
#pragma once

namespace vtr::uring {

// Each datagram that `fd` sends from now on has IPv4's DF bit, and one that its interface doesn't
// take is refused (EMSGSIZE). What the kernel has heard of a path's size by ICMP is not asked
// (IP_PMTUDISC_PROBE, for both families of a dual-stack socket). False: the kernel refused, or
// `fd` is no such socket, and it is as it was.
[[nodiscard]] bool never_fragment(int fd) noexcept;

} // namespace vtr::uring
