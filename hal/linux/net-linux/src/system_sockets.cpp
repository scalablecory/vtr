// The sockets of a system_network, of the family that the machine has: opening them, and what
// differs between the two in an operation.
#include <vtr/net/system_sockets.hpp>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <vtr/io/error.hpp>
#include <vtr/net/free_port.hpp>

namespace vtr::net {

namespace {

io::ipv6_endpoint endpoint_of(const ::sockaddr_storage& at) noexcept {
  if (at.ss_family == AF_INET)
    return io::ipv6_endpoint(uring::from_sockaddr(reinterpret_cast<const ::sockaddr_in&>(at)));
  if (at.ss_family == AF_INET6)
    return uring::from_sockaddr(reinterpret_cast<const ::sockaddr_in6&>(at));
  return {};
}

} // namespace

// Every address of an IPv4 socket is `::`, as it was given.
io::ipv6_endpoint detail::bound_to(int fd) noexcept {
  ::sockaddr_storage here{};
  ::socklen_t size = sizeof here;
  if (::getsockname(fd, reinterpret_cast<::sockaddr*>(&here), &size) != 0)
    return {};
  const io::ipv6_endpoint at = endpoint_of(here);
  return here.ss_family == AF_INET && at.v4().address().is_any()
             ? io::ipv6_endpoint(io::ipv6_address::any(), at.port())
             : at;
}

namespace {

// Whether the kernel has IPv6 and this system no address of it, not even ::1: then the list of
// them is there and empty.
bool no_ipv6_address() noexcept {
  const int list = ::open("/proc/net/if_inet6", O_RDONLY | O_CLOEXEC);
  if (list < 0)
    return false;
  char first = 0;
  const bool none = ::read(list, &first, 1) == 0;
  ::close(list);
  return none;
}

// What an address that this system does not have, or has no way to, means for an IPv6 one.
bool lacks_ipv6(io::error code) noexcept {
  return (code == io::error::address_unavailable || code == io::error::network_unreachable) &&
         no_ipv6_address();
}

// An address as a socket of one family takes it.
struct socket_address {
  union {
    ::sockaddr_in four;
    ::sockaddr_in6 six;
  };
  ::socklen_t size;
  [[nodiscard]] const ::sockaddr* get() const noexcept {
    return reinterpret_cast<const ::sockaddr*>(&four);
  }
};
// `at` is IPv4 or `::` when `ipv6` is not.
socket_address for_socket(bool ipv6, const io::ipv6_endpoint& at) noexcept {
  socket_address out{};
  if (ipv6) {
    out.six = uring::to_sockaddr(at);
    out.size = sizeof out.six;
  } else {
    out.four = uring::to_sockaddr(at.v4()); // of `::` it is 0.0.0.0
    out.size = sizeof out.four;
  }
  return out;
}
bool needs_ipv6(const io::ipv6_endpoint& at) noexcept {
  return !at.is_v4() && !at.address().is_any();
}

void must(int result) {
  if (result < 0)
    io::raise_failure(uring::from_errno(errno));
}
void turn(int fd, int level, int option, int value) {
  must(::setsockopt(fd, level, option, &value, sizeof value));
}

// A new socket, until somebody takes it.
class new_socket {
public:
  explicit new_socket(int fd) : fd_(fd) { must(fd); }
  new_socket(new_socket&& other) noexcept : fd_(other.take()) {}
  new_socket& operator=(new_socket&&) = delete;
  ~new_socket() {
    if (fd_ >= 0)
      ::close(fd_);
  }
  [[nodiscard]] int fd() const noexcept { return fd_; }
  [[nodiscard]] int take() noexcept { return std::exchange(fd_, -1); }

private:
  int fd_;
};
new_socket open_socket(bool ipv6, int type) {
  new_socket made(::socket(ipv6 ? AF_INET6 : AF_INET, type | SOCK_CLOEXEC, 0));
  if (ipv6) // whatever net.ipv6.bindv6only says
    turn(made.fd(), IPPROTO_IPV6, IPV6_V6ONLY, 0);
  return made;
}
void bind_to(int fd, bool ipv6, const io::ipv6_endpoint& at) {
  const socket_address here = for_socket(ipv6, at);
  if (::bind(fd, here.get(), here.size) == 0)
    return;
  const io::error why = uring::from_errno(errno);
  if (needs_ipv6(at) && lacks_ipv6(why))
    raise<invalid_argument>(system_error::no_ipv6);
  io::raise_failure(why);
}

} // namespace

namespace detail {

namespace {
// What a connect to `to` over a socket of either family asks the ring for.
struct connect_ops : uring::connect_ops {
  struct params_type {
    int fd;
    bool ipv6;
    io::ipv6_endpoint to;
  };
  static io::result<bool> submit(uring::ring& on, table_type::slot& s,
                                 const params_type& what) noexcept {
    return what.ipv6 ? uring::connect6_ops::submit(on, s, {what.fd, what.to})
                     : uring::connect_ops::submit(on, s, {what.fd, what.to.v4()});
  }
};
// Not values of connect: it throws them itself, for it knows the address.
constexpr bool no_way_there(io::error code) noexcept {
  return code == io::error::address_unavailable || code == io::error::network_unreachable;
}
} // namespace

// Not because there is no descriptor just now: then the sockets say that.
bool opens_ipv6() noexcept {
  const int fd = ::socket(AF_INET6, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd >= 0)
    ::close(fd);
  return fd >= 0 || (errno != EAFNOSUPPORT && errno != EPERM && errno != EACCES);
}

accept_ops::result_type accept_ops::finish(uring::ring& on, table_type::slot& s) noexcept {
  if (s.result < 0)
    return std::unexpected(uring::from_errno(static_cast<int>(-s.result)));
  return system_stream(on, static_cast<int>(s.result)); // options come from the listener
}

receive_ops::result_type receive_ops::finish(uring::ring& on, table_type::slot& s) noexcept {
  if (s.result < 0 || s.payload.addr.sin_family != AF_INET)
    return uring::recvmsg6_ops::finish(on, s);
  auto four = uring::recvmsg_ops::finish(on, s);
  return {io::datagram_info<io::ipv6_endpoint>{
              .size = four.status->size,
              .source = io::ipv6_endpoint(four.status->source),
              .destination = io::ipv6_address::mapped(four.status->destination),
              .truncated = four.status->truncated},
          std::move(four.buffer)};
}

io::result<bool> send_ops::submit(uring::ring& on, table_type::slot& s,
                                  const params_type& what) noexcept {
  if (what.ipv6)
    return uring::sendmsg6_ops::submit(on, s, {what.fd, what.to});
  if (what.fd >= 0 && needs_ipv6(what.to))
    return std::unexpected(io::error::unsupported);
  return uring::sendmsg_ops::submit(on, s, {what.fd, what.to.v4()});
}

void send_ops::raise(io::error code) {
  if (code == io::error::unsupported || lacks_ipv6(code))
    vtr::raise<invalid_argument>(system_error::no_ipv6);
  io::raise_failure(code);
}

task<io::outcome<system_stream>> connect(uring::ring& on, bool ipv6, io::ipv6_endpoint to,
                                         io::cancel_token stop) {
  if (!ipv6 && needs_ipv6(to))
    raise<connection_failure>(system_error::no_ipv6);
  system_stream made(on, open_socket(ipv6, SOCK_STREAM).take());
  // What is written goes when it is written (vtr/net/network.hpp).
  turn(made.fd(), IPPROTO_TCP, TCP_NODELAY, 1);
  const auto ended = co_await io::slot_awaiter<uring::detail::raising<connect_ops, &no_way_there>>(
      on, vtr::lease{}, {made.fd(), ipv6, to}, stop);
  if (ended)
    co_return std::move(made);
  if (no_way_there(ended.error())) {
    if (needs_ipv6(to) && lacks_ipv6(ended.error()))
      raise<connection_failure>(system_error::no_ipv6);
    io::raise_failure(ended.error());
  }
  co_return std::unexpected(ended.error());
}

} // namespace detail

io::ipv6_endpoint system_stream::peer_endpoint() const noexcept {
  ::sockaddr_storage there{};
  ::socklen_t size = sizeof there;
  if (::getpeername(fd(), reinterpret_cast<::sockaddr*>(&there), &size) != 0)
    return {};
  return endpoint_of(there);
}
io::ipv6_endpoint system_stream::local_endpoint() const noexcept { return detail::bound_to(fd()); }

namespace {

// A UDP socket at any port of `at`'s address, which nobody reads; for its number.
class held_udp_port {
public:
  held_udp_port(bool ipv6, const io::ipv6_endpoint& at) noexcept
      : fd_(::socket(ipv6 ? AF_INET6 : AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)) {
    if (fd_ < 0)
      return;
    const int off = 0;
    if (ipv6) // as open_socket
      (void)::setsockopt(fd_, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof off);
    const socket_address here = for_socket(ipv6, at);
    if (::bind(fd_, here.get(), here.size) == 0)
      port_ = detail::bound_to(fd_).port();
  }
  held_udp_port(const held_udp_port&) = delete;
  held_udp_port& operator=(const held_udp_port&) = delete;
  ~held_udp_port() {
    if (fd_ >= 0)
      ::close(fd_);
  }
  // 0 when the system gave none.
  [[nodiscard]] std::uint16_t port() const noexcept { return port_; }

private:
  int fd_;
  std::uint16_t port_ = 0;
};

int listen_at(bool ipv6, const io::ipv6_endpoint& at) {
  new_socket door = open_socket(ipv6, SOCK_STREAM);
  turn(door.fd(), SOL_SOCKET, SO_REUSEADDR, 1);
  bind_to(door.fd(), ipv6, at);
  turn(door.fd(), IPPROTO_TCP, TCP_NODELAY, 1); // for its streams, as connect's
  // The kernel cuts it to net.core.somaxconn, which can be set higher than SOMAXCONN is.
  constexpr int backlog = std::numeric_limits<int>::max();
  must(::listen(door.fd(), backlog));
  return door.take();
}

} // namespace

int detail::listening_socket(bool ipv6, const io::ipv6_endpoint& at) {
  if (!ipv6 && needs_ipv6(at))
    raise<invalid_argument>(system_error::no_ipv6);
  detail::raise_descriptor_limit();
  return listen_at_free_port(
      at, [ipv6](const io::ipv6_endpoint& there) { return held_udp_port(ipv6, there); },
      [ipv6](const io::ipv6_endpoint& there) { return listen_at(ipv6, there); });
}
system_listener::system_listener(uring::ring& on, bool ipv6, const io::ipv6_endpoint& at)
    : socket_(on, detail::listening_socket(ipv6, at)) {}
io::ipv6_endpoint system_listener::local_endpoint() const noexcept {
  return detail::bound_to(socket_.fd());
}

system_socket::system_socket(uring::ring& on, bool ipv6, const io::ipv6_endpoint& at, sharing who)
    : ipv6_(ipv6) {
  if (!ipv6 && needs_ipv6(at))
    raise<invalid_argument>(system_error::no_ipv6);
  socket_ = uring::fd_handle(on, open_socket(ipv6, SOCK_DGRAM).take());
  if (who == sharing::with_cores)
    turn(socket_.fd(), SOL_SOCKET, SO_REUSEPORT, 1);
  bind_to(socket_.fd(), ipv6, at);
  // The address that each datagram was sent to.
  if (ipv6)
    turn(socket_.fd(), IPPROTO_IPV6, IPV6_RECVPKTINFO, 1);
  else
    turn(socket_.fd(), IPPROTO_IP, IP_PKTINFO, 1);
}
io::ipv6_endpoint system_socket::local_endpoint() const noexcept {
  return detail::bound_to(socket_.fd());
}

} // namespace vtr::net
