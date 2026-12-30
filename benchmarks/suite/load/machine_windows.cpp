#include "machine_windows.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <mswsock.h>

#include <Windows.h>

#include <cstdint>
#include <vtr/io/error.hpp>

namespace vtr::iocp::testing {
// Of the guard (hal/windows/iocp/tests/fixtures.hpp says what it does).
const char* let_machine(std::uint32_t machine);
} // namespace vtr::iocp::testing

namespace load {
namespace {

bool machine_named = false;

[[noreturn]] void raise_last() {
  vtr::io::raise_failure(vtr::iocp::from_win32(static_cast<std::uint32_t>(::WSAGetLastError())));
}
template <class T>
void set(SOCKET socket, int level, int name, const T& value) {
  if (::setsockopt(socket, level, name, reinterpret_cast<const char*>(&value), sizeof value) != 0)
    raise_last();
}

} // namespace

std::string call_machine(const std::string& host) {
  const auto at = vtr::io::parse_ipv4(host);
  if (!at)
    return "--h3-to-machine takes a server named by its IPv4 address, not " + host;
  if (!at->is_loopback()) // which needs nobody's leave
    if (const char* const why = vtr::iocp::testing::let_machine(at->value))
      return "--h3-to-machine: " + host + " is not asked: " + why;
  machine_named = true;
  return {};
}
bool calls_machine() noexcept { return machine_named; }

vtr::iocp::udp6_socket connected_to(vtr::iocp::port& on, const vtr::io::ipv6_endpoint& to) {
  constexpr DWORD yes = 1;
  constexpr DWORD no = 0;
  const SOCKET made = ::WSASocketW(AF_INET6, SOCK_DGRAM, 0, nullptr, 0,
                                   WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
  if (made == INVALID_SOCKET)
    raise_last();
  if (!on.attach(made)) {
    ::closesocket(made);
    raise_last();
  }
  vtr::iocp::udp6_socket out;
  out.handle() = vtr::iocp::socket_handle(on, made);
  // As udp6_socket::bind sets them (hal/windows/iocp/src/net.cpp).
  set(made, IPPROTO_IPV6, IPV6_V6ONLY, no);
  set(made, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, yes);
  set(made, SOL_SOCKET, SO_RANDOMIZE_PORT, yes);
  set(made, IPPROTO_IP, IP_PKTINFO, yes);
  set(made, IPPROTO_IPV6, IPV6_PKTINFO, yes);
  BOOL report = FALSE;
  DWORD none = 0;
  for (const DWORD code : {SIO_UDP_CONNRESET, SIO_UDP_NETRESET})
    if (::WSAIoctl(made, code, &report, sizeof report, nullptr, 0, &none, nullptr, nullptr) != 0)
      raise_last();
  const vtr::iocp::socket_address native = vtr::iocp::to_native(to);
  if (::connect(made, reinterpret_cast<const ::sockaddr*>(native.bytes.data()), native.size) != 0)
    raise_last();
  return out;
}

} // namespace load
