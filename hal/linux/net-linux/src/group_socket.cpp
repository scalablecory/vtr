// The sockets of a system_neighborhood: port 5353 of one link, in the group of multicast DNS
// (RFC 6762), beside whoever else on this computer is there.
#include <vtr/net/system_neighborhood.hpp>

#include <cerrno>
#include <cstring>
#include <linux/in6.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vtr/core/failure.hpp>

namespace vtr::net {

namespace {

constexpr std::uint32_t group4 = 0xe00000fb; // 224.0.0.251
constexpr ::in6_addr group6 = {{{0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xfb}}};

// A descriptor that is closed unless it is given away.
struct opened {
  explicit opened(int as) noexcept : fd(as) {}
  opened(const opened&) = delete;
  opened& operator=(const opened&) = delete;
  ~opened() {
    if (fd >= 0)
      ::close(fd);
  }
  int fd;
};

// Zero, or the errno.
template <class T>
int set(int fd, int level, int option, const T& value) noexcept {
  return ::setsockopt(fd, level, option, &value, sizeof value) == 0 ? 0 : errno;
}
int first_failure(std::initializer_list<int> results) noexcept {
  for (const int each : results)
    if (each != 0)
      return each;
  return 0;
}

// Another program with the port also says SO_REUSEADDR, or keeps it to itself. SO_REUSEPORT would
// let the system give each datagram to one of them.
constexpr int yes = 1, no = 0, whole_link = 255; // RFC 6762 11: a TTL of 255

// Zero, or the errno.
int prepare4(int fd, unsigned link, std::uint16_t port) noexcept {
  ::ip_mreqn at{};
  at.imr_multiaddr.s_addr = htonl(group4);
  at.imr_ifindex = static_cast<int>(link);
  if (const int failed = first_failure({set(fd, IPPROTO_IP, IP_MULTICAST_IF, at),
                                        set(fd, IPPROTO_IP, IP_MULTICAST_TTL, whole_link),
                                        set(fd, IPPROTO_IP, IP_TTL, whole_link)}))
    return failed;
  if (port == 0)
    return 0; // it gets one with its first datagram
  if (const int failed = first_failure({set(fd, SOL_SOCKET, SO_REUSEADDR, yes),
                                        // else also what other sockets of this computer joined
                                        set(fd, IPPROTO_IP, IP_MULTICAST_ALL, no),
                                        set(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, at)}))
    return failed;
  ::sockaddr_in here{};
  here.sin_family = AF_INET;
  here.sin_port = htons(port);
  here.sin_addr = at.imr_multiaddr;
  return ::bind(fd, reinterpret_cast<const ::sockaddr*>(&here), sizeof here) == 0 ? 0 : errno;
}
int prepare6(int fd, unsigned link, std::uint16_t port) noexcept {
  const int number = static_cast<int>(link);
  if (const int failed = first_failure({set(fd, IPPROTO_IPV6, IPV6_V6ONLY, yes),
                                        set(fd, IPPROTO_IPV6, IPV6_MULTICAST_IF, number),
                                        set(fd, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, whole_link),
                                        set(fd, IPPROTO_IPV6, IPV6_UNICAST_HOPS, whole_link)}))
    return failed;
  if (port == 0)
    return 0;
  const ::ipv6_mreq at{.ipv6mr_multiaddr = group6, .ipv6mr_interface = link};
  if (const int failed = first_failure(
          {set(fd, SOL_SOCKET, SO_REUSEADDR, yes), set(fd, IPPROTO_IPV6, IPV6_ADD_MEMBERSHIP, at)}))
    return failed;
  ::sockaddr_in6 here{};
  here.sin6_family = AF_INET6;
  here.sin6_port = htons(port);
  here.sin6_addr = group6;
  here.sin6_scope_id = link; // of a group of the link: the socket then belongs to it
  return ::bind(fd, reinterpret_cast<const ::sockaddr*>(&here), sizeof here) == 0 ? 0 : errno;
}

[[noreturn]] void refuse(int why) {
  if (why == ENODEV || why == ENXIO)
    raise<state_conflict>(errc::not_found);
  if (why == EPERM || why == EACCES || why == EAFNOSUPPORT)
    raise<io_failure>(neighborhood_error::not_allowed);
  if (why == EMFILE || why == ENFILE)
    raise<out_of_space>(errc::no_descriptors);
  if (why == ENOBUFS || why == ENOMEM)
    raise<out_of_space>(errc::no_buffer_space);
  io::raise_failure(uring::from_errno(why));
}

std::uint16_t port_of(int fd) noexcept {
  ::sockaddr_storage here{};
  ::socklen_t size = sizeof here;
  if (fd < 0 || ::getsockname(fd, reinterpret_cast<::sockaddr*>(&here), &size) != 0)
    return 0;
  return ntohs(here.ss_family == AF_INET6 ? reinterpret_cast<const ::sockaddr_in6&>(here).sin6_port
                                          : reinterpret_cast<const ::sockaddr_in&>(here).sin_port);
}

io::ipv6_endpoint endpoint_of(const ::sockaddr_storage& from) noexcept {
  if (from.ss_family == AF_INET) {
    const auto& four = reinterpret_cast<const ::sockaddr_in&>(from);
    return io::ipv6_endpoint(
        io::ipv4_endpoint({ntohl(four.sin_addr.s_addr)}, ntohs(four.sin_port)));
  }
  if (from.ss_family != AF_INET6)
    return {};
  const auto& six = reinterpret_cast<const ::sockaddr_in6&>(from);
  io::ipv6_address address;
  std::memcpy(address.bytes.data(), six.sin6_addr.s6_addr, address.bytes.size());
  return {address, ntohs(six.sin6_port)};
}

} // namespace

namespace detail {

io::result<bool> readable_ops::submit(uring::ring& on, table_type::slot& s,
                                      const int& fd) noexcept {
  if (fd < 0)
    return std::unexpected(io::error::closed);
  const auto entry = prep(on, s, IORING_OP_POLL_ADD, fd);
  if (!entry)
    return std::unexpected(entry.error());
  (*entry)->poll32_events = POLLIN;
  s.payload.on_terminal = nullptr;
  return false;
}
readable_ops::result_type readable_ops::finish(uring::ring&, table_type::slot& s) noexcept {
  // Closed while it waited: also when there was something, for the descriptor is gone by now.
  if (s.payload.fd_closed)
    return {std::unexpected(io::error::closed), std::move(s.buffer)};
  if (s.result >= 0)
    return {true, std::move(s.buffer)};
  return {std::unexpected(uring::from_errno(static_cast<int>(-s.result))), std::move(s.buffer)};
}

group_receive_ops::result_type group_receive_ops::finish(uring::ring& on,
                                                         table_type::slot& s) noexcept {
  auto ready = readable_ops::finish(on, s);
  if (!ready.status)
    return {std::unexpected(ready.status.error()), std::move(ready.buffer)};
  io::datagram_info<io::ipv6_endpoint> info;
  ::epoll_event which{};
  // The two take turns: the system puts the one that it named at the end of its list.
  if (::epoll_wait(s.payload.fd, &which, 1, 0) != 1)
    return {info, std::move(ready.buffer)};
  const std::span<std::byte> room = ready.buffer.spare();
  ::sockaddr_storage from{};
  ::iovec into{.iov_base = room.data(), .iov_len = room.size()};
  ::msghdr message{};
  message.msg_name = &from;
  message.msg_namelen = sizeof from;
  message.msg_iov = &into;
  message.msg_iovlen = 1;
  const ::ssize_t got = ::recvmsg(which.data.fd, &message, MSG_DONTWAIT);
  if (got < 0) {
    // Its sum was wrong: the system sees that only now, and has dropped it.
    if (errno == EAGAIN || errno == EINTR)
      return {info, std::move(ready.buffer)};
    return {std::unexpected(uring::from_errno(errno)), std::move(ready.buffer)};
  }
  info.size = static_cast<std::size_t>(got);
  info.source = endpoint_of(from);
  info.truncated = (message.msg_flags & MSG_TRUNC) != 0;
  ready.buffer.commit(info.size);
  return {info, std::move(ready.buffer)};
}

} // namespace detail

system_group_socket::system_group_socket(uring::ring& on, unsigned link, std::uint16_t port)
    : both_(on, ::epoll_create1(EPOLL_CLOEXEC)), link_(link) {
  if (!both_.valid())
    refuse(errno);
  constexpr int kind = SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK;
  opened four(::socket(AF_INET, kind, 0));
  if (four.fd < 0)
    refuse(errno);
  // The options say EADDRNOTAVAIL for a link that is not there, as for one without an address; and
  // if_indextoname would need a descriptor of its own.
  ::ifreq named{};
  named.ifr_ifindex = static_cast<int>(link);
  if (::ioctl(four.fd, SIOCGIFNAME, &named) != 0)
    refuse(errno);
  if (const int failed = prepare4(four.fd, link, port))
    refuse(failed);
  add(four.fd, four_, on);
  four.fd = -1;
  // A system without IPv6, or that has none on this link, is on it with IPv4 alone.
  opened six(::socket(AF_INET6, kind, 0));
  if (const int failed = six.fd < 0 ? errno : prepare6(six.fd, link, port)) {
    if (failed == EAFNOSUPPORT || failed == EADDRNOTAVAIL || failed == ENODEV || failed == EINVAL)
      return;
    refuse(failed);
  }
  add(six.fd, six_, on);
  six.fd = -1;
}

// `as` owns it, if this returns.
void system_group_socket::add(int fd, uring::fd_handle& as, uring::ring& on) {
  ::epoll_event of{};
  of.events = EPOLLIN;
  of.data.fd = fd;
  if (::epoll_ctl(both_.fd(), EPOLL_CTL_ADD, fd, &of) != 0)
    refuse(errno);
  as = uring::fd_handle(on, fd);
}

system_group_socket::send_awaiter system_group_socket::send_to(vtr::lease buffer,
                                                               const io::ipv6_endpoint& to,
                                                               io::cancel_token stop) noexcept {
  if (stop.requested())
    return {{std::unexpected(io::error::canceled), std::move(buffer)}};
  if (!both_.valid())
    return {{std::unexpected(io::error::closed), std::move(buffer)}};
  const int fd = to.is_v4() ? four_.fd() : six_.fd();
  if (fd < 0)
    return {{std::unexpected(io::error::network_unreachable), std::move(buffer)}};
  ::sockaddr_in four{};
  ::sockaddr_in6 six{};
  ::msghdr message{};
  if (to.is_v4()) {
    four.sin_family = AF_INET;
    four.sin_port = htons(to.port());
    four.sin_addr.s_addr = htonl(to.v4().address().value);
    message.msg_name = &four;
    message.msg_namelen = sizeof four;
  } else {
    six.sin6_family = AF_INET6;
    six.sin6_port = htons(to.port());
    const io::ipv6_address address = to.address();
    std::memcpy(six.sin6_addr.s6_addr, address.bytes.data(), address.bytes.size());
    if (address.is_link_local())
      six.sin6_scope_id = link_;
    message.msg_name = &six;
    message.msg_namelen = sizeof six;
  }
  const std::span<const std::byte> bytes = buffer.bytes();
  ::iovec from{.iov_base = const_cast<std::byte*>(bytes.data()), .iov_len = bytes.size()};
  message.msg_iov = &from;
  message.msg_iovlen = 1;
  const ::ssize_t sent = ::sendmsg(fd, &message, MSG_DONTWAIT | MSG_NOSIGNAL);
  if (sent < 0) {
    // No address of this family yet, or the link went: there is no way now, as without a route.
    const bool no_way = errno == EADDRNOTAVAIL || errno == ENODEV || errno == ENETDOWN;
    return {{std::unexpected(no_way ? io::error::network_unreachable : uring::from_errno(errno)),
             std::move(buffer)}};
  }
  return {{static_cast<std::size_t>(sent), std::move(buffer)}};
}

io::ipv6_endpoint system_group_socket::local_endpoint() const noexcept {
  return {{}, port_of(four_.fd())};
}

void system_group_socket::close() noexcept {
  four_.close();
  six_.close();
  both_.close();
}

} // namespace vtr::net
