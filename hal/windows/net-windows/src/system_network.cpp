// system_network: making its port, saying why there is none, and IPv4 without IPv6.
#include <algorithm>
#include <vtr/net/system_network.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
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

// What is written goes when it is written (vtr/net/network.hpp), and this computer is asked
// once: its answer cannot get lost.
iocp::tcp_options options_for(const io::ipv6_endpoint& to) noexcept {
  const bool here = to.is_v4() ? to.v4().address().is_loopback() : to.address().is_loopback();
  return {.nodelay = true, .single_try = here};
}

// Over an IPv4 socket. The stream reads and writes as any other; its endpoints are not
// asked for by those who hold it as a byte stream.
task<io::outcome<iocp::tcp6_stream>> connect_ipv4(iocp::port& port, io::ipv6_endpoint to,
                                                  io::cancel_token stop) {
  if (!to.is_v4())
    raise<connection_failure>(errc::network_unreachable);
  auto made = co_await iocp::connect(port, to.v4(), stop, options_for(to));
  if (!made)
    co_return std::unexpected(made.error());
  co_return iocp::tcp6_stream(made->release());
}

} // namespace

std::uint64_t system_time::unix_ms() const noexcept {
  ::FILETIME now{};
  ::GetSystemTimePreciseAsFileTime(&now);
  // In 100 ns since 1601, 369 years (89 of them leap years) before 1970.
  constexpr std::uint64_t per_ms = 10'000;
  constexpr std::uint64_t until_1970 = std::uint64_t{369 * 365 + 89} * 24 * 3600 * 1000 * per_ms;
  const std::uint64_t since_1601 = (std::uint64_t{now.dwHighDateTime} << 32) | now.dwLowDateTime;
  return (std::max(since_1601, until_1970) - until_1970) / per_ms;
}

// The port has IPv6's functions only where an IPv6 socket could be opened.
system_network::system_network()
    : port_(open_port()), has_ipv6_(port_.functions(true).connect != nullptr) {}

task<io::outcome<iocp::tcp6_stream>> system_network::connect(io::ipv6_endpoint to,
                                                             io::cancel_token stop) {
  return has_ipv6_ ? iocp::connect(port_, to, stop, options_for(to))
                   : connect_ipv4(port_, to, stop);
}

} // namespace vtr::net
