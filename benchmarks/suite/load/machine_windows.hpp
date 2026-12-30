// HTTP/3 from Windows to a machine on Hyper-V's Default Switch (--h3-to-machine), which is for a
// trial that somebody watches: Windows' firewall may ask about it. Without the option nothing here
// is used, and the guard that every Windows program of this tree has refuses such a socket
// (hal/windows/iocp/tests/iocp_loopback_only.cpp).
#pragma once

#include <string>
#include <vtr/io/address.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/iocp/port.hpp>

namespace load {

// From now on connections by QUIC have connected sockets, and the guard lets them go to `host`: an
// IPv4 address on the switch, or on this computer. Before any other thread begins. Empty, or why
// not.
[[nodiscard]] std::string call_machine(const std::string& host);
[[nodiscard]] bool calls_machine() noexcept;

// A UDP socket that is bound by its connect() alone: Windows gives it a port of its own at the one
// address that leads to `to`, and it takes datagrams from `to` alone.
// Throws: what the error of socket, an option or connect maps to.
[[nodiscard]] vtr::iocp::udp6_socket connected_to(vtr::iocp::port& on,
                                                  const vtr::io::ipv6_endpoint& to);

} // namespace load
