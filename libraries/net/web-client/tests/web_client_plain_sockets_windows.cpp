// plain_sockets.hpp on Windows.
#include "plain_sockets.hpp"
#include <vtr/testing/testing.hpp>

#include <winsock2.h>
#include <ws2tcpip.h>

namespace vtr::iocp::testing { // hal/windows/iocp/tests/iocp_loopback_only.cpp
void refuse_sockets(int count, int error, int after = 0) noexcept;
}

namespace fixture {

namespace {
// Winsock, for the program: the port has its own reference, which goes with it.
struct winsock {
  winsock() {
    ::WSADATA data;
    REQUIRE(::WSAStartup(MAKEWORD(2, 2), &data) == 0);
  }
};
SOCKET stream_socket(int family) {
  static const winsock started;
  const SOCKET made = ::WSASocketW(family, SOCK_STREAM, 0, nullptr, 0,
                                   WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
  REQUIRE(made != INVALID_SOCKET);
  return made;
}
SOCKET native(native_socket socket) { return static_cast<SOCKET>(socket); }
} // namespace

native_socket listen_on_loopback(std::uint16_t* out_port) {
  const SOCKET door = stream_socket(AF_INET);
  ::sockaddr_in at{};
  at.sin_family = AF_INET;
  at.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
  int size = sizeof(at);
  REQUIRE(::bind(door, reinterpret_cast<::sockaddr*>(&at), size) == 0);
  REQUIRE(::listen(door, 16) == 0);
  ::getsockname(door, reinterpret_cast<::sockaddr*>(&at), &size);
  *out_port = ::ntohs(at.sin_port);
  return static_cast<native_socket>(door);
}

native_socket take(native_socket door) {
  return static_cast<native_socket>(::accept(native(door), nullptr, nullptr));
}

bool hear(native_socket client) {
  char heard[4096];
  return ::recv(native(client), heard, sizeof(heard), 0) > 0;
}

void end_with(native_socket client, std::string_view said) {
  (void)::send(native(client), said.data(), static_cast<int>(said.size()), 0);
  ::closesocket(native(client));
}

void stop(native_socket door, std::thread& taking) {
  ::closesocket(native(door)); // ends the accept under way
  taking.join();
}

// A listener that decides about each connection first, and never does: Windows answers the
// caller only then.
silent_door::silent_door() {
  const SOCKET door = stream_socket(AF_INET6);
  held_.push_back(static_cast<native_socket>(door));
  const BOOL decides = TRUE;
  REQUIRE(::setsockopt(door, SOL_SOCKET, SO_CONDITIONAL_ACCEPT,
                       reinterpret_cast<const char*>(&decides), sizeof(decides)) == 0);
  ::sockaddr_in6 at{};
  at.sin6_family = AF_INET6;
  at.sin6_addr.u.Byte[15] = 1;
  int size = sizeof(at);
  REQUIRE(::bind(door, reinterpret_cast<::sockaddr*>(&at), size) == 0);
  REQUIRE(::listen(door, 8) == 0);
  ::getsockname(door, reinterpret_cast<::sockaddr*>(&at), &size);
  port = ::ntohs(at.sin6_port);
}
silent_door::~silent_door() {
  for (const native_socket each : held_)
    ::closesocket(native(each));
}

all_descriptors::all_descriptors() {
  (void)limit_before_; // Linux's
  vtr::iocp::testing::refuse_sockets(1'000'000, WSAEMFILE);
}
all_descriptors::~all_descriptors() { vtr::iocp::testing::refuse_sockets(0, 0); }

} // namespace fixture
