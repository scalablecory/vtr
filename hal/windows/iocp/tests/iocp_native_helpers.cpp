#include "receive_fixture.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <Windows.h>

namespace vtr::iocp::testing {

void set_buffers(native_socket socket, int bytes) {
  const auto* value = reinterpret_cast<const char*>(&bytes);
  VTR_ASSERT(::setsockopt(socket, SOL_SOCKET, SO_SNDBUF, value, sizeof bytes) == 0);
  VTR_ASSERT(::setsockopt(socket, SOL_SOCKET, SO_RCVBUF, value, sizeof bytes) == 0);
}

int option_of(native_socket socket, int level, int name) {
  int value = 0;
  int size = sizeof value;
  VTR_ASSERT(::getsockopt(socket, level, name, reinterpret_cast<char*>(&value), &size) == 0);
  return value;
}

std::size_t send_now(native_socket socket, std::span<const std::byte> bytes) {
  const int sent = ::send(socket, reinterpret_cast<const char*>(bytes.data()),
                          static_cast<int>(bytes.size()), 0);
  VTR_ASSERT(sent >= 0 || ::WSAGetLastError() == WSAEWOULDBLOCK);
  return sent > 0 ? static_cast<std::size_t>(sent) : 0;
}
void no_delay(native_socket socket) {
  const int on = 1;
  VTR_ASSERT(::setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on),
                          sizeof on) == 0);
}

unsigned open_handles() {
  DWORD count = 0;
  VTR_ASSERT(::GetProcessHandleCount(::GetCurrentProcess(), &count) != 0);
  return count;
}

} // namespace vtr::iocp::testing
