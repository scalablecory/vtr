#include "native.hpp"

#include <algorithm>
#include <cstring>
#include <memory>
#include <vtr/io/gather.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/iocp/unattached.hpp>

#include <mstcpip.h>

namespace vtr::iocp {

namespace {
template <class E>
constexpr bool is_v6 = std::is_same_v<E, io::ipv6_endpoint>;

template <class T>
io::result<void> set_option(native_socket socket, int level, int name, const T& value) noexcept {
  if (::setsockopt(socket, level, name, reinterpret_cast<const char*>(&value), sizeof value) != 0)
    return std::unexpected(from_win32(static_cast<std::uint32_t>(::WSAGetLastError())));
  return {};
}
constexpr DWORD on = 1;
constexpr DWORD off = 0;

// Throws what `code` maps to, as io::raise_failure does, with Windows' number.
[[noreturn]] void raise_code(int code) {
  const auto its = static_cast<windows_code>(code);
  switch (to_errc(its)) {
  case errc::address_in_use:
    raise<state_conflict>(its);
  case errc::address_unavailable:
  case errc::invalid_argument:
  case errc::unsupported:
    raise<invalid_argument>(its);
  case errc::no_buffer_space:
  case errc::no_descriptors:
    raise<out_of_space>(its);
  case errc::io_failure:
    raise<io_failure>(its);
  default:
    io::raise_failure(from_win32(static_cast<std::uint32_t>(code)));
  }
}
[[noreturn]] void raise_last() { raise_code(::WSAGetLastError()); }
void raise_unless(const io::result<void>& done) {
  if (!done)
    io::raise_failure(done.error());
}

// An overlapped socket on `p`, dual-stack when it is IPv6; no_socket with
// WSAGetLastError() saying why.
native_socket open_socket(port& p, bool v6, int type, bool registered) noexcept {
  const DWORD flags = WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT;
  const SOCKET socket = ::WSASocketW(v6 ? AF_INET6 : AF_INET, type, 0, nullptr, 0,
                                     registered ? flags | WSA_FLAG_REGISTERED_IO : flags);
  if (socket == INVALID_SOCKET)
    return no_socket;
  if ((!v6 || set_option(socket, IPPROTO_IPV6, IPV6_V6ONLY, off)) && p.attach(socket))
    return socket;
  const int code = ::WSAGetLastError();
  ::closesocket(socket);
  ::WSASetLastError(code);
  return no_socket;
}
// Throws: what the error of socket or its options maps to.
socket_handle new_socket(port& p, bool v6, int type, bool registered = false) {
  const native_socket socket = open_socket(p, v6, type, registered);
  if (socket == no_socket)
    raise_last();
  return {p, socket};
}
bool bind_socket(native_socket socket, const socket_address& at) noexcept {
  return ::bind(socket, reinterpret_cast<const ::sockaddr*>(at.bytes.data()), at.size) == 0;
}
// How often a bind to any port is tried. Windows now and then refuses one, as out of
// buffers or in use, with thousands of ports free; each try makes it choose again.
constexpr int port_tries = 8;

// What ::listen is told for a queue of so many. It takes a plain number for 200 at most,
// SOMAXCONN too; only winsock2.h's SOMAXCONN_HINT, a negative number, asks for more. Windows
// takes one over 65,535 as that.
constexpr int queue_of(int backlog) noexcept {
  constexpr int most_plain = 200;
  return backlog <= most_plain ? backlog : SOMAXCONN_HINT(backlog);
}

// Throws: state_conflict (address_in_use), also when another program holds the port
// exclusively (WSAEACCES); invalid_argument (address_unavailable); out_of_space when Windows
// finds none for any_port in every try; io_failure.
void bind_or_raise(native_socket socket, const socket_address& at, bool any_port) {
  for (int tries = any_port ? port_tries : 1; tries > 0; --tries) {
    if (bind_socket(socket, at))
      return;
    const int code = ::WSAGetLastError();
    if (code != WSAENOBUFS && code != WSAEADDRINUSE)
      break;
  }
  const int code = ::WSAGetLastError();
  if (any_port && code == WSAEADDRINUSE) // no port that the caller named is in use
    io::raise_failure(io::error::no_buffer_space);
  raise_code(code);
}

// Throws: as bind_or_raise.
void listen_or_raise(native_socket socket, const socket_address& at, bool any_port, int backlog) {
  raise_unless(set_option(socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, on));
  bind_or_raise(socket, at, any_port);
  if (::listen(socket, queue_of(backlog)) != 0)
    raise_last();
}

using name_function = int(WSAAPI*)(SOCKET, ::sockaddr*, int*);
template <class E>
E name_of(native_socket socket, name_function function) noexcept {
  socket_address at;
  int size = static_cast<int>(at.bytes.size());
  if (function(socket, reinterpret_cast<::sockaddr*>(at.bytes.data()), &size) != 0)
    return {};
  return from_native<E>(std::span<const std::byte>(at.bytes).first(static_cast<std::size_t>(size)));
}

// --- transfers ------------------------------------------------------------------------------

// Received bytes are the lease's before anyone sees the result, or drops it.
std::int64_t commit_received(op_slot& s, std::int64_t result) noexcept {
  if (result > 0)
    s.buffer.commit(static_cast<std::uint32_t>(result));
  return result;
}

// A send's end: shuts the write side down after one that asked for it, and closes it to
// later writes when Windows took a part it does not tell.
std::int64_t end_send(op_slot& s, std::int64_t result) noexcept {
  socket_handle* socket = s.payload.owner;
  if (socket == nullptr)
    // The socket was closed before a shutdown it still owed: not what was asked for.
    return s.payload.shutdown_after && result >= 0 ? failed(WSAENOTSOCK) : result;
  using side = socket_handle::write_side;
  if (result < 0) {
    // Refused inside the call: nothing was sent, and the stream stays as it was.
    socket->set_output(s.payload.ready ? side::open : side::lost);
    return result;
  }
  if (s.payload.shutdown_after && ::shutdown(socket->socket(), SD_SEND) != 0) {
    socket->set_output(side::lost);
    return failed(static_cast<DWORD>(::WSAGetLastError()));
  }
  return result;
}

// Sends `buffers`, `size` bytes in all, with the option of `params`.
io::result<bool> submit_send(port& p, op_slot& s, const send_params& params, ::WSABUF* buffers,
                             std::uint32_t count, std::uint32_t size, bool shutdown) noexcept {
  auto& native = native_of(s);
  s.payload.wanted = size;
  s.payload.shutdown_after = shutdown;
  s.payload.on_terminal = &end_send;
  params.socket->track(s);
  if (shutdown)
    params.socket->set_output(socket_handle::write_side::shut);
  DWORD sent = 0;
  const bool ok = ::WSASend(params.socket->socket(), buffers, count, &sent, 0, &native.overlapped,
                            nullptr) == 0;
  return started(p, s, ok, sent);
}
// The error of a write that may not start, if any.
io::result<void> writable(const socket_handle& socket) noexcept {
  if (!socket.valid() || socket.output() != socket_handle::write_side::open)
    return std::unexpected(io::error::closed);
  return {};
}
} // namespace

io::error detail::failure_of(const op_slot& s) noexcept {
  const io::error code = from_win32(static_cast<std::uint32_t>(-s.result));
  return code == io::error::canceled && s.payload.socket_closed ? io::error::closed : code;
}

transfer_ops::result_type transfer_ops::finish(port&, op_slot& s) noexcept {
  if (s.result < 0)
    return {std::unexpected(detail::failure_of(s)), std::move(s.buffer)};
  return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
}

io::result<bool> receive_ops::submit(port& p, op_slot& s, const params_type& socket) noexcept {
  if (!socket->valid())
    return std::unexpected(io::error::closed);
  const auto spare = s.buffer.spare();
  if (spare.empty())
    return std::unexpected(io::error::invalid_argument);
  auto& native = start_native(p, s);
  s.payload.on_terminal = &commit_received;
  socket->track(s);
  ::WSABUF buffer{static_cast<ULONG>(spare.size()), reinterpret_cast<char*>(spare.data())};
  DWORD received = 0;
  DWORD flags = 0;
  // Winsock copies the descriptor before it returns; the bytes and the OVERLAPPED stay.
  const bool ok =
      ::WSARecv(socket->socket(), &buffer, 1, &received, &flags, &native.overlapped, nullptr) == 0;
  return started(p, s, ok, received);
}

io::result<bool> send_ops::submit(port& p, op_slot& s, const send_params& params) noexcept {
  if (auto ok = writable(*params.socket); !ok)
    return std::unexpected(ok.error());
  const auto bytes = s.buffer.bytes();
  if (bytes.empty() && !params.mode.ends()) {
    // A flush of no bytes: each write before it ended when Windows had its bytes.
    s.result = 0;
    return true;
  }
  start_native(p, s);
  ::WSABUF buffer{static_cast<ULONG>(bytes.size()), reinterpret_cast<char*>(bytes.data())};
  return submit_send(p, s, params, &buffer, 1, buffer.len, params.mode.ends());
}

owned_send_ops::result_type owned_send_ops::finish(port& p, op_slot& s) noexcept {
  auto done = transfer_ops::finish(p, s);
  if (done.status)
    done.buffer.reset();
  return done;
}

io::result<bool> gather_send_ops::submit(port& p, op_slot& s, const send_params& params) noexcept {
  if (auto ok = writable(*params.socket); !ok)
    return std::unexpected(ok.error());
  const io::gather::table table = io::gather::read(s.buffer);
  const auto scratch = io::gather::scratch(s.buffer);
  static_assert(sizeof(::WSABUF) == 2 * sizeof(void*)); // what the scratch has room for
  void* at = scratch.data();
  std::size_t space = scratch.size();
  if (std::align(alignof(::WSABUF), sizeof(::WSABUF) * io::gather::max_ranges, at, space) ==
      nullptr)
    return std::unexpected(io::error::invalid_argument);
  auto* buffers = static_cast<::WSABUF*>(at);
  // One call takes at most this much, since it counts bytes in 32 bits; more goes as a
  // partial write, whose option waits for the rest.
  constexpr std::size_t most = std::size_t{1} << 30;
  std::size_t size = 0;
  std::uint32_t count = 0;
  bool all = true;
  for (std::uint32_t i = table.first; i < table.count; ++i) {
    const std::size_t taken = std::min(table.r[i].size, most - size);
    all &= taken == table.r[i].size;
    if (taken == 0)
      continue;
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): Windows only reads it
    auto* data = const_cast<std::byte*>(table.r[i].data);
    ::new (static_cast<void*>(buffers + count++))::WSABUF{static_cast<ULONG>(taken),
                                                          reinterpret_cast<char*>(data)};
    size += taken;
  }
  if (count == 0)
    ::new (static_cast<void*>(buffers + count++))::WSABUF{0, nullptr};
  start_native(p, s);
  return submit_send(p, s, params, buffers, count, static_cast<std::uint32_t>(size),
                     all && params.mode.ends());
}

// --- streams --------------------------------------------------------------------------------

template <io::endpoint E>
void basic_tcp_stream<E>::shutdown_write() {
  using side = socket_handle::write_side;
  if (!socket_.valid() || socket_.output() == side::lost)
    io::raise_failure(io::error::closed);
  if (socket_.output() == side::shut)
    return;
  if (::shutdown(socket_.socket(), SD_SEND) != 0)
    raise_last();
  socket_.set_output(side::shut);
}

template <io::endpoint E>
void basic_tcp_stream<E>::abort() noexcept {
  if (!socket_.valid())
    return;
  // Lingering for no time makes closesocket reset the connection. Should the option not be
  // set, the close is orderly, which is the most a closed socket can do.
  (void)set_option(socket_.socket(), SOL_SOCKET, SO_LINGER, ::linger{1, 0});
  socket_.close();
}

template <io::endpoint E>
E basic_tcp_stream<E>::peer_endpoint() const noexcept {
  return name_of<E>(socket_.socket(), &::getpeername);
}
template <io::endpoint E>
E basic_tcp_stream<E>::local_endpoint() const noexcept {
  return name_of<E>(socket_.socket(), &::getsockname);
}

namespace {
// ConnectEx to `to`.
struct connect_ops : ops_base {
  struct params_type {
    socket_handle* socket;
    socket_address to;
    bool v6;
  };
  using result_type = io::result<void>;
  static io::result<bool> submit(port& p, op_slot& s, const params_type& params) noexcept {
    auto& native = start_native(p, s);
    s.payload.on_terminal = [](op_slot& slot, std::int64_t result) noexcept -> std::int64_t {
      // Until then the socket has no peer address and refuses a shutdown.
      if (result >= 0 && slot.payload.owner != nullptr &&
          ::setsockopt(slot.payload.owner->socket(), SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, nullptr,
                       0) != 0)
        return failed(static_cast<DWORD>(::WSAGetLastError()));
      return result;
    };
    params.socket->track(s);
    const auto function = reinterpret_cast<LPFN_CONNECTEX>(p.functions(params.v6).connect);
    DWORD sent = 0;
    // Winsock copies the address before it returns.
    const bool ok = function(params.socket->socket(),
                             reinterpret_cast<const ::sockaddr*>(params.to.bytes.data()),
                             params.to.size, nullptr, 0, &sent, &native.overlapped) != FALSE;
    return started(p, s, ok, 0);
  }
  static result_type finish(port&, op_slot& s) noexcept {
    if (s.result < 0)
      return std::unexpected(detail::failure_of(s));
    return {};
  }
  static result_type fail(io::error e, vtr::lease&&) noexcept { return std::unexpected(e); }
};

// connect, for the coroutines below; returns the socket or a value.
template <io::endpoint E>
vtr::task<io::outcome<basic_tcp_stream<E>>> open_stream(port& p, E to, io::cancel_token t,
                                                        tcp_options o) {
  socket_handle socket = new_socket(p, is_v6<E>, SOCK_STREAM, o.registered_io);
  if (o.nodelay)
    raise_unless(set_option(socket.socket(), IPPROTO_TCP, TCP_NODELAY, on));
  // ConnectEx takes only a bound socket.
  bind_or_raise(socket.socket(), to_native(E{}), true);
  auto done = co_await io::slot_awaiter<detail::raising<connect_ops>>(
      p, vtr::lease{}, {&socket, to_native(to), is_v6<E>}, t);
  if (!done)
    co_return std::unexpected(done.error());
  co_return basic_tcp_stream<E>(std::move(socket));
}
} // namespace

vtr::task<io::outcome<tcp_stream>> connect(port& p, io::ipv4_endpoint to, io::cancel_token t,
                                           tcp_options o) {
  return open_stream(p, to, t, o);
}
vtr::task<io::outcome<tcp6_stream>> connect(port& p, io::ipv6_endpoint to, io::cancel_token t,
                                            tcp_options o) {
  return open_stream(p, to, t, o);
}

// --- listeners -----------------------------------------------------------------------------

namespace {
// An accept's end: the opened socket becomes the connection, or is closed when there is
// none or nobody takes it.
std::int64_t end_accept(op_slot& s, std::int64_t result) noexcept {
  const native_socket accepted = s.payload.accepted;
  const socket_handle* listener = s.payload.owner;
  if (result >= 0 && listener == nullptr)
    result = failed(WSAENOTSOCK); // the listener was closed: its end, not a stream
  if (result >= 0) {
    // The stream takes the listener's properties, and has a peer address, from here on. A
    // refusal means that the connection ended while it waited.
    const native_socket from = listener->socket();
    if (!set_option(accepted, SOL_SOCKET, SO_UPDATE_ACCEPT_CONTEXT, from) ||
        (s.payload.nodelay && !set_option(accepted, IPPROTO_TCP, TCP_NODELAY, on)))
      result = failed(WSAECONNABORTED);
  }
  if (result < 0 || s.state == io::slot_state::abandoned) {
    ::closesocket(accepted);
    s.payload.accepted = no_socket;
  }
  return result;
}
} // namespace

io::result<bool> accept_base::submit(port& p, op_slot& s, const accept_params& params) noexcept {
  if (!params.listener->valid())
    return std::unexpected(io::error::closed);
  const native_socket socket = open_socket(p, params.v6, SOCK_STREAM, params.options.registered_io);
  if (socket == no_socket)
    return std::unexpected(from_win32(static_cast<std::uint32_t>(::WSAGetLastError())));
  auto& native = start_native(p, s);
  native.accepted = {};
  s.payload.accepted = socket;
  s.payload.nodelay = params.options.nodelay;
  s.payload.on_terminal = &end_accept;
  params.listener->track(s);
  DWORD received = 0;
  constexpr DWORD room = native_operation::accept_address;
  const bool ok = ::AcceptEx(params.listener->socket(), socket, native.accepted.data(), 0, room,
                             room, &received, &native.overlapped) != FALSE;
  return started(p, s, ok, 0);
}

template <io::endpoint E>
basic_tcp_listener<E> basic_tcp_listener<E>::listen(port& p, const E& ep, int backlog,
                                                    const tcp_options& o) {
  basic_tcp_listener listener;
  listener.socket_ = new_socket(p, is_v6<E>, SOCK_STREAM, o.registered_io);
  listener.options_ = o;
  listen_or_raise(listener.socket_.socket(), to_native(ep), ep.port() == 0, backlog);
  return listener;
}

template <io::endpoint E>
E basic_tcp_listener<E>::local_endpoint() const noexcept {
  return name_of<E>(socket_.socket(), &::getsockname);
}

// --- a listener without a port ---------------------------------------------------------------

// Winsock counts who uses it: each port does, and each of these, which may outlive the ports.
unattached_listener::unattached_listener(const io::ipv6_endpoint& at, int backlog,
                                         const tcp_options& options) {
  if (options.registered_io)
    raise<invalid_argument>(errc::invalid_argument);
  ::WSADATA data;
  if (::WSAStartup(MAKEWORD(2, 2), &data) != 0)
    io::raise_failure(io::error::io_failure);
  try {
    socket_ = ::WSASocketW(AF_INET6, SOCK_STREAM, 0, nullptr, 0,
                           WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    if (socket_ == no_socket)
      raise_last();
    raise_unless(set_option(socket_, IPPROTO_IPV6, IPV6_V6ONLY, off));
    raise_unless(set_option(socket_, IPPROTO_TCP, TCP_NODELAY, DWORD{options.nodelay}));
    ::u_long at_once = 1;
    if (::ioctlsocket(socket_, FIONBIO, &at_once) != 0)
      raise_last();
    listen_or_raise(socket_, to_native(at), at.port() == 0, backlog);
  } catch (...) {
    close();
    ::WSACleanup();
    throw;
  }
}
unattached_listener::~unattached_listener() {
  close();
  ::WSACleanup();
}

io::result<native_socket> unattached_listener::accept() noexcept {
  if (socket_ == no_socket)
    return std::unexpected(io::error::closed);
  // It has the listener's options, and what a port does not expect of a socket: that it does
  // not wait, and its event, which has to go first.
  const native_socket made = ::accept(socket_, nullptr, nullptr);
  if (made == no_socket) {
    const int code = ::WSAGetLastError();
    return std::unexpected(code == WSAEWOULDBLOCK ? nobody
                                                  : from_win32(static_cast<std::uint32_t>(code)));
  }
  ::u_long waits = 0;
  if (::WSAEventSelect(made, nullptr, 0) != 0 || ::ioctlsocket(made, FIONBIO, &waits) != 0) {
    ::closesocket(made);
    return std::unexpected(io::error::connection_aborted);
  }
  return made;
}

void unattached_listener::announce_by(void* event) {
  if (socket_ == no_socket)
    io::raise_failure(io::error::closed);
  if (::WSAEventSelect(socket_, event, FD_ACCEPT) != 0)
    raise_last();
}

io::ipv6_endpoint unattached_listener::local_endpoint() const noexcept {
  return name_of<io::ipv6_endpoint>(socket_, &::getsockname);
}

void unattached_listener::close() noexcept {
  if (const native_socket mine = std::exchange(socket_, no_socket); mine != no_socket)
    ::closesocket(mine);
}

void discard(native_socket socket) noexcept { ::closesocket(socket); }

// --- datagrams ------------------------------------------------------------------------------

namespace {
// What a datagram socket's failure means where a stream's code says something else.
std::int64_t end_datagram(op_slot& s, std::int64_t result) noexcept {
  switch (-result) {
  case WSAECONNRESET: // a port unreachable, reported by the call itself
    return failed(WSAECONNREFUSED);
  case WSAENETRESET: // the TTL ran out on the way
    return failed(WSAEHOSTUNREACH);
  default:
    (void)s;
    return result;
  }
}
std::int64_t end_receive_message(op_slot& s, std::int64_t result) noexcept {
  // A datagram longer than the room: its first bytes fill it.
  if (-result == WSAEMSGSIZE || -result == ERROR_MORE_DATA) {
    result = s.payload.wanted;
    native_of(s).datagram.header.dwFlags |= MSG_TRUNC;
  }
  return commit_received(s, end_datagram(s, result));
}

// The address a datagram was sent to, from its ancillary data; unspecified without it.
template <class E>
typename E::address_type destination_of(::WSAMSG& header) noexcept {
  typename E::address_type found{};
  for (::WSACMSGHDR* c = WSA_CMSG_FIRSTHDR(&header); c != nullptr;
       c = WSA_CMSG_NXTHDR(&header, c)) {
    if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO) {
      ::in_pktinfo info;
      std::memcpy(&info, WSA_CMSG_DATA(c), sizeof info);
      const io::ipv4_address v4{::ntohl(info.ipi_addr.s_addr)};
      if constexpr (is_v6<E>)
        found = io::ipv6_address::mapped(v4);
      else
        found = v4;
    } else if constexpr (is_v6<E>) {
      if (c->cmsg_level == IPPROTO_IPV6 && c->cmsg_type == IPV6_PKTINFO) {
        ::in6_pktinfo info;
        std::memcpy(&info, WSA_CMSG_DATA(c), sizeof info);
        std::memcpy(found.bytes.data(), &info.ipi6_addr, found.bytes.size());
      }
    }
  }
  return found;
}

// The options of a bound socket.
io::result<void> apply(native_socket socket, const udp_options& o) noexcept {
  io::result<void> ok;
  if (o.broadcast)
    ok = set_option(socket, SOL_SOCKET, SO_BROADCAST, on);
  if (!ok || o.multicast_group.is_any())
    return ok;
  ::ip_mreq group{};
  group.imr_multiaddr.s_addr = ::htonl(o.multicast_group.value);
  group.imr_interface.s_addr = ::htonl(o.multicast_interface.value);
  ok = set_option(socket, IPPROTO_IP, IP_ADD_MEMBERSHIP, group);
  if (ok)
    ok = set_option(socket, IPPROTO_IP, IP_MULTICAST_TTL, DWORD{o.multicast_ttl});
  if (ok)
    ok = set_option(socket, IPPROTO_IP, IP_MULTICAST_LOOP, DWORD{o.multicast_loop});
  if (ok && !o.multicast_interface.is_any())
    ok = set_option(socket, IPPROTO_IP, IP_MULTICAST_IF, group.imr_interface);
  return ok;
}
io::result<void> apply(native_socket, const udp6_options&) noexcept { return {}; }

// Has Windows report each datagram's destination. A dual-stack socket is asked for both
// families', which it refuses once it is bound.
io::result<void> report_destinations(native_socket socket, bool v6) noexcept {
  io::result<void> ok = set_option(socket, IPPROTO_IP, IP_PKTINFO, on);
  if (ok && v6)
    ok = set_option(socket, IPPROTO_IPV6, IPV6_PKTINFO, on);
  return ok;
}

// Has Windows end receives with the ICMP errors that earlier datagrams met, or drop them: a
// port unreachable, and hops that ran out, which a Registered I/O socket has no option for.
io::result<void> report_unreachable(native_socket socket, bool report, bool registered) noexcept {
  BOOL value = report ? TRUE : FALSE;
  DWORD none = 0;
  for (const DWORD code : {SIO_UDP_CONNRESET, SIO_UDP_NETRESET})
    if ((code != SIO_UDP_NETRESET || !registered) &&
        ::WSAIoctl(socket, code, &value, sizeof value, nullptr, 0, &none, nullptr, nullptr) != 0)
      return std::unexpected(from_win32(static_cast<std::uint32_t>(::WSAGetLastError())));
  return {};
}

// Who else may be bound to the port. With SO_EXCLUSIVEADDRUSE Windows would refuse the socket of
// the next processor.
io::result<void> share_port(native_socket socket, bool reuse_address,
                            std::optional<std::uint16_t> processor) noexcept {
  if (!processor)
    return set_option(socket, SOL_SOCKET, reuse_address ? SO_REUSEADDR : SO_EXCLUSIVEADDRUSE, on);
  VTR_ASSERT(!reuse_address);
  USHORT which = *processor;
  DWORD none = 0;
  if (::WSAIoctl(socket, SIO_CPU_AFFINITY, &which, sizeof which, nullptr, 0, &none, nullptr,
                 nullptr) != 0)
    return std::unexpected(from_win32(static_cast<std::uint32_t>(::WSAGetLastError())));
  return {};
}
} // namespace

io::result<bool> receive_message_base::submit(port& p, op_slot& s,
                                              const params_type& params) noexcept {
  if (!params.socket->valid())
    return std::unexpected(io::error::closed);
  auto& native = start_native(p, s);
  auto& message = native.datagram;
  const auto spare = s.buffer.spare();
  message.buffer = {static_cast<ULONG>(spare.size()), reinterpret_cast<char*>(spare.data())};
  message.header.name = reinterpret_cast<::sockaddr*>(&message.from);
  message.header.namelen = sizeof message.from;
  message.header.lpBuffers = &message.buffer;
  message.header.dwBufferCount = 1;
  message.header.Control = {static_cast<ULONG>(message.control.size()), message.control.data()};
  s.payload.wanted = message.buffer.len;
  s.payload.on_terminal = &end_receive_message;
  params.socket->track(s);
  const auto function = reinterpret_cast<LPFN_WSARECVMSG>(p.functions(params.v6).receive_message);
  DWORD received = 0;
  const bool ok = function(params.socket->socket(), &message.header, &received, &native.overlapped,
                           nullptr) == 0;
  return started(p, s, ok, received);
}

template <io::endpoint E>
receive_message_ops<E>::result_type receive_message_ops<E>::finish(port&, op_slot& s) noexcept {
  if (s.result < 0)
    return {std::unexpected(detail::failure_of(s)), std::move(s.buffer)};
  auto& message = native_of(s).datagram;
  io::datagram_info<E> info;
  info.size = static_cast<std::size_t>(s.result);
  info.truncated = (message.header.dwFlags & MSG_TRUNC) != 0;
  info.source = from_native<E>(std::as_bytes(std::span(&message.from, 1)));
  info.destination = destination_of<E>(message.header);
  return {info, std::move(s.buffer)};
}

io::result<bool> send_message_ops::submit(port& p, op_slot& s, const params_type& params) noexcept {
  if (!params.socket->valid())
    return std::unexpected(io::error::closed);
  auto& native = start_native(p, s);
  s.payload.on_terminal = &end_datagram;
  params.socket->track(s);
  const auto bytes = s.buffer.bytes();
  ::WSABUF buffer{static_cast<ULONG>(bytes.size()), reinterpret_cast<char*>(bytes.data())};
  DWORD sent = 0;
  // Winsock copies the descriptor and the address before it returns.
  const bool ok = ::WSASendTo(params.socket->socket(), &buffer, 1, &sent, 0,
                              reinterpret_cast<const ::sockaddr*>(params.to.bytes.data()),
                              params.to.size, &native.overlapped, nullptr) == 0;
  return started(p, s, ok, sent);
}

template <io::endpoint E>
basic_udp_socket<E> basic_udp_socket<E>::bind(port& p, const E& ep, const options_type& o) {
  basic_udp_socket udp;
  udp.socket_ = new_socket(p, is_v6<E>, SOCK_DGRAM, o.registered_io);
  const native_socket socket = udp.socket_.socket();
  raise_unless(share_port(socket, o.reuse_address, o.processor));
  if (ep.port() == 0) // Windows otherwise hands out ports in order
    raise_unless(set_option(socket, SOL_SOCKET, SO_RANDOMIZE_PORT, on));
  raise_unless(report_destinations(socket, is_v6<E>));
  raise_unless(report_unreachable(socket, o.report_unreachable, o.registered_io));
  bind_or_raise(socket, to_native(ep), ep.port() == 0);
  raise_unless(apply(socket, o));
  return udp;
}

template <io::endpoint E>
E basic_udp_socket<E>::local_endpoint() const noexcept {
  return name_of<E>(socket_.socket(), &::getsockname);
}

template <io::endpoint E>
void basic_udp_socket<E>::set_ttl(std::uint8_t ttl) {
  if (!socket_.valid())
    io::raise_failure(io::error::closed);
  constexpr int level = is_v6<E> ? IPPROTO_IPV6 : IPPROTO_IP;
  constexpr int unicast = is_v6<E> ? IPV6_UNICAST_HOPS : IP_TTL;
  constexpr int multicast = is_v6<E> ? IPV6_MULTICAST_HOPS : IP_MULTICAST_TTL;
  DWORD hops = ttl;
  if (ttl == 0) {
    // The machine's default is what a new socket has.
    const socket_handle fresh = new_socket(socket_.owner(), is_v6<E>, SOCK_DGRAM);
    int size = sizeof hops;
    if (::getsockopt(fresh.socket(), level, unicast, reinterpret_cast<char*>(&hops), &size) != 0)
      raise_last();
  }
  raise_unless(set_option(socket_.socket(), level, unicast, hops));
  raise_unless(set_option(socket_.socket(), level, multicast, ttl == 0 ? DWORD{1} : hops));
}

template <io::endpoint E>
bool basic_udp_socket<E>::never_fragment() noexcept {
  constexpr DWORD probe = IP_PMTUDISC_PROBE;
  // Windows refuses the option of a family that the bound address rules out.
  bool v4 = true, v6 = false;
  if constexpr (is_v6<E>) {
    const io::ipv6_address at = local_endpoint().address();
    v4 = at.is_any() || at.is_v4_mapped();
    v6 = !at.is_v4_mapped();
  }
  if (v4 && !set_option(socket_.socket(), IPPROTO_IP, IP_MTU_DISCOVER, probe))
    return false;
  return !v6 || set_option(socket_.socket(), IPPROTO_IPV6, IPV6_MTU_DISCOVER, probe);
}

template class basic_tcp_stream<io::ipv4_endpoint>;
template class basic_tcp_stream<io::ipv6_endpoint>;
template class basic_tcp_listener<io::ipv4_endpoint>;
template class basic_tcp_listener<io::ipv6_endpoint>;
template class basic_udp_socket<io::ipv4_endpoint>;
template class basic_udp_socket<io::ipv6_endpoint>;
template struct receive_message_ops<io::ipv4_endpoint>;
template struct receive_message_ops<io::ipv6_endpoint>;

} // namespace vtr::iocp
