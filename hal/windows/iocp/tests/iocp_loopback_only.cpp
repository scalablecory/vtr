// Linked into every Windows program of this tree's tests, examples and benchmarks that stands on
// iocp (cmake/vtr.cmake, _vtr_guard_network): it ends a program that would let another machine
// reach it, before Windows is asked. A UDP socket bound, or a TCP socket listening, on any
// address but loopback opens a port to the network and makes Windows' firewall ask the person at
// the screen; and the first datagram of a UDP socket that nobody bound binds it to any address.
// An outgoing TCP socket may be bound to any address: it accepts nothing. A bind to an address
// that no machine has goes to Windows, which refuses it. Only in a program whose CMake line says
// ASKS_NAMES may a UDP socket be bound to port 0 of any address, as one that asks a name server
// is.
//
// Winsock's functions are called through import pointers, which the linker takes from here
// instead of ws2_32's import library; so this sees every call in the program, the library's
// own too. It does not see a call made inside another DLL.
//
// It also ends a program with a failure that leaves the computer short of ports. Windows has
// 16,384 for outgoing connections, for all programs together, and the end that closes a TCP
// connection first keeps its port for two minutes. So a test's clients end with a reset
// (SO_LINGER for no time, or a stream's abort()), or let the server close first. At the program's
// end it counts the ports that wait after a connection to one of its own listeners; it knows
// nothing of clients of a server in another program.
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>
#include <vtr/core/panic.hpp>

#include <winsock2.h>
#include <ws2tcpip.h>

#include <Windows.h>
#include <iphlpapi.h>

namespace {
// The ports that this program has listened at, a bit for each.
std::array<std::atomic<std::uint32_t>, 65536 / 32> listened{};
void note_listened(std::uint16_t port) {
  listened[port / 32].fetch_or(std::uint32_t{1} << (port % 32), std::memory_order_relaxed);
}
bool has_listened(DWORD port_in_network_order) {
  const std::uint16_t port = ::ntohs(static_cast<std::uint16_t>(port_in_network_order));
  return (listened[port / 32].load(std::memory_order_relaxed) >> (port % 32) & 1) != 0;
}

// The rows of one of Windows' tables of connections that wait for the end of their two minutes and
// went to a port of this program. Called by its name, so that no program links iphlpapi for it.
template <class Table>
int waiting_in(const char* name) {
  const HMODULE library = ::LoadLibraryW(L"iphlpapi.dll");
  const auto read = library == nullptr
                        ? nullptr
                        : reinterpret_cast<ULONG(WINAPI*)(Table*, ULONG*, BOOL)>(
                              reinterpret_cast<void*>(::GetProcAddress(library, name)));
  if (read == nullptr)
    return 0;
  std::vector<std::uint64_t> room;
  ULONG size = 0;
  ULONG status = ERROR_INSUFFICIENT_BUFFER;
  for (int i = 0; i < 8 && status == ERROR_INSUFFICIENT_BUFFER; ++i) { // it may grow meanwhile
    room.resize(size / 8 + 1);
    size = static_cast<ULONG>(room.size() * 8);
    status = read(reinterpret_cast<Table*>(room.data()), &size, FALSE);
  }
  if (status != NO_ERROR)
    return 0;
  const auto* const table = reinterpret_cast<const Table*>(room.data());
  int count = 0;
  for (DWORD i = 0; i < table->dwNumEntries; ++i)
    if (table->table[i].State == MIB_TCP_STATE_TIME_WAIT &&
        has_listened(table->table[i].dwRemotePort))
      ++count;
  return count;
}

// How many ports a program may leave so. Two dozen such programs in two minutes leave the
// computer a quarter of its ports.
constexpr int most_ports_left = 500;
} // namespace

namespace vtr::iocp::testing {
int ports_left() { // declared in fixtures.hpp
  return waiting_in<::MIB_TCPTABLE>("GetTcpTable") + waiting_in<::MIB_TCP6TABLE>("GetTcp6Table");
}
void end_if_ports_are_left(int most) { // declared in fixtures.hpp
  if (const int left = ports_left(); left > most) {
    std::fprintf(stderr,
                 "this program leaves %d of the computer's ports for outgoing connections in use "
                 "for two minutes\n",
                 left);
    vtr::panic("a test's clients closed first: let them end with a reset (SO_LINGER, abort())");
  }
}
} // namespace vtr::iocp::testing

namespace {
bool is_loopback(const ::sockaddr* at, int size) {
  if (at->sa_family == AF_INET && size >= static_cast<int>(sizeof(::sockaddr_in)))
    return (::ntohl(reinterpret_cast<const ::sockaddr_in*>(at)->sin_addr.s_addr) >> 24) == 127;
  if (at->sa_family != AF_INET6 || size < static_cast<int>(sizeof(::sockaddr_in6)))
    return false;
  const ::in6_addr& address = reinterpret_cast<const ::sockaddr_in6*>(at)->sin6_addr;
  return IN6_IS_ADDR_LOOPBACK(&address) ||
         (IN6_IS_ADDR_V4MAPPED(&address) && address.u.Byte[12] == 127);
}

// In 192.0.2.0/24, which is set aside for documentation (RFC 5737).
bool is_nobodys(const ::sockaddr* at, int size) {
  return at->sa_family == AF_INET && size >= static_cast<int>(sizeof(::sockaddr_in)) &&
         (::ntohl(reinterpret_cast<const ::sockaddr_in*>(at)->sin_addr.s_addr) >> 8) == 0xc00002;
}

// Port 0 of every address: how a socket is bound that asks a name server and takes its
// answer. A port that the program names would be open to who knows it.
bool is_a_clients(const ::sockaddr* at, int size) {
  if (at->sa_family == AF_INET && size >= static_cast<int>(sizeof(::sockaddr_in))) {
    const auto* v4 = reinterpret_cast<const ::sockaddr_in*>(at);
    return v4->sin_port == 0 && v4->sin_addr.s_addr == INADDR_ANY;
  }
  if (at->sa_family != AF_INET6 || size < static_cast<int>(sizeof(::sockaddr_in6)))
    return false;
  const auto* v6 = reinterpret_cast<const ::sockaddr_in6*>(at);
  return v6->sin6_port == 0 && IN6_IS_ADDR_UNSPECIFIED(&v6->sin6_addr);
}

template <class F>
F winsock(const char* name) {
  return reinterpret_cast<F>(
      reinterpret_cast<void*>(::GetProcAddress(::GetModuleHandleW(L"ws2_32.dll"), name)));
}

// The binds to let through first, those to refuse then, and with what error (refuse_binds).
int binds_to_allow = 0;
int binds_to_refuse = 0;
int refusal = 0;
// The sockets to let through first, those to refuse then, and with what error (refuse_sockets).
int sockets_to_allow = 0;
int sockets_to_refuse = 0;
int socket_refusal = 0;
// Whether this machine is to look like one without IPv6 (without_ipv6).
bool no_ipv6 = false;

} // namespace

namespace vtr::iocp::testing {
#ifdef VTR_TEST_ASKS_NAMES
constexpr bool asks_names = true;
#else
constexpr bool asks_names = false;
#endif
// Declared in fixtures.hpp.
bool may_bind_datagrams(const void* address, int size, bool asks) noexcept {
  const auto* at = static_cast<const ::sockaddr*>(address);
  return is_loopback(at, size) || is_nobodys(at, size) || (asks && is_a_clients(at, size));
}
} // namespace vtr::iocp::testing

namespace {
SOCKET WSAAPI checked_socket(int family, int type, int protocol, LPWSAPROTOCOL_INFOW info,
                             GROUP group, DWORD flags) {
  if (sockets_to_allow > 0) {
    --sockets_to_allow;
  } else if (sockets_to_refuse > 0) {
    --sockets_to_refuse;
    ::WSASetLastError(socket_refusal);
    return INVALID_SOCKET;
  }
  if (no_ipv6 && family == AF_INET6) {
    ::WSASetLastError(WSAEAFNOSUPPORT);
    return INVALID_SOCKET;
  }
  static const auto real = winsock<decltype(&::WSASocketW)>("WSASocketW");
  return real(family, type, protocol, info, group, flags);
}

int WSAAPI checked_bind(SOCKET socket, const ::sockaddr* at, int size) {
  if (binds_to_allow > 0) {
    --binds_to_allow;
  } else if (binds_to_refuse > 0) {
    --binds_to_refuse;
    ::WSASetLastError(refusal);
    return SOCKET_ERROR;
  }
  int type = 0;
  int length = sizeof type;
  const bool stream =
      ::getsockopt(socket, SOL_SOCKET, SO_TYPE, reinterpret_cast<char*>(&type), &length) == 0 &&
      type == SOCK_STREAM;
  using namespace vtr::iocp::testing;
  if (!stream && !may_bind_datagrams(at, size, asks_names))
    vtr::panic("a test bound a datagram socket to an address other than loopback");
  static const auto real = winsock<decltype(&::bind)>("bind");
  return real(socket, at, size);
}

int WSAAPI checked_listen(SOCKET socket, int backlog) {
  ::sockaddr_storage at{};
  int size = sizeof at;
  if (::getsockname(socket, reinterpret_cast<::sockaddr*>(&at), &size) == 0) {
    if (!is_loopback(reinterpret_cast<const ::sockaddr*>(&at), size))
      vtr::panic("a test listened on an address other than loopback");
    // Of both families the port lies at the same place.
    note_listened(::ntohs(reinterpret_cast<const ::sockaddr_in*>(&at)->sin_port));
    [[maybe_unused]] static const int asked =
        std::atexit([] { vtr::iocp::testing::end_if_ports_are_left(most_ports_left); });
  }
  static const auto real = winsock<decltype(&::listen)>("listen");
  return real(socket, backlog);
}

int WSAAPI checked_send_to(SOCKET socket, ::WSABUF* buffers, DWORD count, DWORD* sent, DWORD flags,
                           const ::sockaddr* to, int size, ::WSAOVERLAPPED* overlapped,
                           LPWSAOVERLAPPED_COMPLETION_ROUTINE done) {
  ::sockaddr_storage at{};
  int length = sizeof at;
  if (::getsockname(socket, reinterpret_cast<::sockaddr*>(&at), &length) != 0 &&
      ::WSAGetLastError() == WSAEINVAL) // no address yet: Windows would give it every one
    vtr::panic("a test sent a datagram from a socket that is not bound");
  static const auto real = winsock<decltype(&::WSASendTo)>("WSASendTo");
  return real(socket, buffers, count, sent, flags, to, size, overlapped, done);
}
} // namespace

namespace vtr::iocp::testing {
int refuse_binds(int count, int error, int after) noexcept { // declared in fixtures.hpp
  refusal = error;
  binds_to_allow = after;
  return std::exchange(binds_to_refuse, count);
}
void refuse_sockets(int count, int error, int after) noexcept { // declared in fixtures.hpp
  socket_refusal = error;
  sockets_to_allow = after;
  sockets_to_refuse = count;
}
void without_ipv6(bool now) noexcept { no_ipv6 = now; } // declared in fixtures.hpp
} // namespace vtr::iocp::testing

extern "C" {
// The names the compiler gives the import pointers.
extern decltype(&::WSASocketW) const vtr_import_socket __asm__("__imp_WSASocketW");
decltype(&::WSASocketW) const vtr_import_socket = &checked_socket;
extern decltype(&::bind) const vtr_import_bind __asm__("__imp_bind");
extern decltype(&::listen) const vtr_import_listen __asm__("__imp_listen");
decltype(&::bind) const vtr_import_bind = &checked_bind;
decltype(&::listen) const vtr_import_listen = &checked_listen;
extern decltype(&::WSASendTo) const vtr_import_send_to __asm__("__imp_WSASendTo");
decltype(&::WSASendTo) const vtr_import_send_to = &checked_send_to;
}
