// system_network: making its port, saying why there is none, IPv4 without IPv6, and how much a
// UDP socket holds.
#include <algorithm>
#include <cstdio>
#include <limits>
#include <vtr/net/system_network.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <Windows.h>

namespace vtr::net {

namespace {

iocp::port open_port() {
  try {
    return iocp::port();
  } catch (const failure& e) {
    if (e.code() == errc::unsupported)
      raise<io_failure>(system_error::replaced);
    raise<io_failure>(system_error::refused);
  }
}

// What is written goes when it is written (vtr/net/network.hpp).
constexpr iocp::tcp_options at_once{.nodelay = true};

// The unspecified address is this computer (vtr/net/network.hpp), which ConnectEx refuses.
io::ipv6_endpoint reachable(const io::ipv6_endpoint& to) noexcept {
  if (to.is_v4() && to.v4().address().is_any())
    return {io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1)), to.port()};
  if (to.address() == io::ipv6_address::any())
    return {io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1), to.port()};
  return to;
}

// Over an IPv4 socket. The stream reads and writes as any other; its endpoints are not
// asked for by those who hold it as a byte stream.
task<io::outcome<iocp::tcp6_stream>> connect_ipv4(iocp::port& port, io::ipv6_endpoint to,
                                                  io::cancel_token stop) {
  if (!to.is_v4())
    raise<connection_failure>(errc::network_unreachable);
  auto made = co_await iocp::connect(port, to.v4(), stop, at_once);
  if (!made)
    co_return std::unexpected(made.error());
  co_return iocp::tcp6_stream(made->release());
}

} // namespace

detail::held_udp_port::held_udp_port(const io::ipv6_endpoint& at) noexcept
    : socket_(::WSASocketW(AF_INET6, SOCK_DGRAM, 0, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT)) {
  if (socket_ == iocp::no_socket)
    return;
  const DWORD off = 0, on = 1;
  (void)::setsockopt(socket_, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&off),
                     sizeof off);
  // Otherwise Windows hands them out in order, and who tries again gets the next of a block.
  (void)::setsockopt(socket_, SOL_SOCKET, SO_RANDOMIZE_PORT, reinterpret_cast<const char*>(&on),
                     sizeof on);
  ::sockaddr_in6 here{};
  here.sin6_family = AF_INET6;
  std::copy_n(at.address().bytes.data(), sizeof here.sin6_addr,
              reinterpret_cast<std::uint8_t*>(&here.sin6_addr));
  int size = sizeof here;
  if (::bind(socket_, reinterpret_cast<const ::sockaddr*>(&here), size) == 0 &&
      ::getsockname(socket_, reinterpret_cast<::sockaddr*>(&here), &size) == 0)
    port_ = ::ntohs(here.sin6_port);
}
detail::held_udp_port::~held_udp_port() {
  if (socket_ != iocp::no_socket)
    ::closesocket(socket_);
}

std::uint64_t system_time::unix_ns() const noexcept {
  ::FILETIME now{};
  ::GetSystemTimePreciseAsFileTime(&now);
  // In 100 ns since 1601, 369 years (89 of them leap years) before 1970.
  constexpr std::uint64_t per_second = 10'000'000;
  constexpr std::uint64_t until_1970 = std::uint64_t{369 * 365 + 89} * 24 * 3600 * per_second;
  const std::uint64_t since_1601 = (std::uint64_t{now.dwHighDateTime} << 32) | now.dwLowDateTime;
  return (std::max(since_1601, until_1970) - until_1970) * 100;
}

// The port has IPv6's functions only where an IPv6 socket could be opened.
system_network::system_network()
    : port_(open_port()), has_ipv6_(port_.functions(true).connect != nullptr) {}

system_network::~system_network() {
  detail::let_go(loop_, port_, [this] { return port_.table().in_use() != 0; });
}

task<io::outcome<iocp::tcp6_stream>> system_network::connect(io::ipv6_endpoint to,
                                                             io::cancel_token stop) {
  to = reachable(to);
  return has_ipv6_ ? iocp::connect(port_, to, stop, at_once) : connect_ipv4(port_, to, stop);
}

std::string_view system_network::hold_datagrams(const socket_type& on, std::size_t bytes,
                                                std::span<char> room) noexcept {
  const int wanted =
      static_cast<int>(std::min<std::size_t>(bytes, std::numeric_limits<int>::max()));
  // What the socket holds; negative when it cannot be asked.
  const auto held = [&on] {
    int now = 0;
    int size = sizeof now;
    return ::getsockopt(on.socket(), SOL_SOCKET, SO_RCVBUF, reinterpret_cast<char*>(&now), &size) ==
                   0
               ? now
               : -1;
  };
  const int before = held();
  if (before < 0 || before >= wanted)
    return {};
  (void)::setsockopt(on.socket(), SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&wanted),
                     sizeof wanted);
  const int now = held();
  if (now >= wanted || room.empty())
    return {};
  const int size = std::snprintf(
      room.data(), room.size(),
      "while this program is busy, Windows holds %d KiB of the UDP datagrams that come and loses "
      "the rest; the program asked for %d KiB",
      now / 1024, wanted / 1024);
  if (size < 0)
    return {};
  return {room.data(), std::min(static_cast<std::size_t>(size), room.size() - 1)};
}

} // namespace vtr::net
