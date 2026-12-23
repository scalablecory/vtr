#include "fixtures.hpp"

#include <winsock2.h>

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

unsigned open_handles() {
  DWORD count = 0;
  VTR_ASSERT(::GetProcessHandleCount(::GetCurrentProcess(), &count) != 0);
  return count;
}

} // namespace vtr::iocp::testing
