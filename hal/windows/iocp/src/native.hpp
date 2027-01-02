// The Windows view of an operation's storage (op_payload::native), for the backend's sources.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// Winsock's headers come before Windows.h, which would bring in the older Winsock.
#include <winsock2.h>
#include <ws2tcpip.h>

#include <mswsock.h>

#include <Windows.h>

#include <winternl.h>

#include <new>
#include <vtr/iocp/port.hpp>

// Waits of a kernel object delivered to a completion port. ntdll exports them and Microsoft
// documents them, but no SDK header declares them (decision 0214 item 3).
extern "C" {
NTSTATUS NTAPI NtCreateWaitCompletionPacket(HANDLE* packet, ACCESS_MASK access,
                                            POBJECT_ATTRIBUTES attributes);
NTSTATUS NTAPI NtAssociateWaitCompletionPacket(HANDLE packet, HANDLE port, HANDLE object, void* key,
                                               void* overlapped, NTSTATUS status,
                                               ULONG_PTR information, BOOLEAN* already_signaled);
NTSTATUS NTAPI NtCancelWaitCompletionPacket(HANDLE packet, BOOLEAN remove_signaled);
}

namespace vtr::iocp {

static_assert(sizeof(SOCKET) == sizeof(native_socket) && INVALID_SOCKET == no_socket);
static_assert(sizeof(::sockaddr_in6) == sizeof(socket_address::bytes));

namespace detail {
struct receive_state;
}

// What one operation gives Windows. The OVERLAPPED comes first: a completion packet names
// the operation by its address, and `id` then says which slot it is.
struct native_operation {
  ::OVERLAPPED overlapped{};
  io::op_id id{};
  // Datagrams: the message, its one buffer, the sender and the ancillary data.
  struct message {
    ::WSAMSG header{};
    ::WSABUF buffer{};
    ::sockaddr_in6 from{};
    alignas(::WSACMSGHDR) std::array<char, 64> control{};
  };
  // AcceptEx's two addresses, each with the 16 bytes more that it asks for.
  static constexpr ::DWORD accept_address = sizeof(::sockaddr_in6) + 16;
  union {
    message datagram{};
    std::array<char, std::size_t{2} * accept_address> accepted;
    detail::receive_state* receiver; // receive.cpp: whose wait for bytes it is
  };
};
static_assert(sizeof(native_operation) <= sizeof(op_payload::native));
static_assert(alignof(native_operation) <= 8);
static_assert(offsetof(native_operation, overlapped) == 0);

// The slot's Windows state, made anew for an operation about to start.
inline native_operation& start_native(port& p, op_slot& s) noexcept {
  auto* native = ::new (static_cast<void*>(s.payload.native.data())) native_operation;
  native->id = p.table().id_of(s);
  return *native;
}
inline native_operation& native_of(op_slot& s) noexcept {
  return *std::launder(reinterpret_cast<native_operation*>(s.payload.native.data()));
}

// A Windows error code as an operation's result.
constexpr std::int64_t failed(::DWORD code) noexcept { return -static_cast<std::int64_t>(code); }

// The outcome of a call that started the operation in `s`: `ok` with `bytes` when it ended
// inside the call (no packet follows then: port::attach asks for that), else
// WSAGetLastError() says whether it is under way or failed. False: slot_awaiter's "the
// completion comes later", which holds for every case.
inline bool started(port& p, op_slot& s, bool ok, ::DWORD bytes) noexcept {
  if (ok) {
    p.ended(s, bytes);
    return false;
  }
  const int code = ::WSAGetLastError();
  if (code == WSA_IO_PENDING)
    p.pending();
  else
    p.ended(s, failed(static_cast<::DWORD>(code)));
  return false;
}

} // namespace vtr::iocp
