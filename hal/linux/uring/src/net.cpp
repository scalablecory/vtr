#include <vtr/uring/net.hpp>

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <unistd.h>

namespace vtr::uring {

::sockaddr_in to_sockaddr(io::ipv4_endpoint ep) noexcept {
  ::sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(ep.port());
  a.sin_addr.s_addr = htonl(ep.address().value);
  return a;
}
io::ipv4_endpoint from_sockaddr(const ::sockaddr_in& a) noexcept {
  return {{ntohl(a.sin_addr.s_addr)}, ntohs(a.sin_port)};
}

namespace {
template <class T>
io::result<void> set_option(int fd, int level, int name, const T& value) noexcept {
  if (::setsockopt(fd, level, name, &value, sizeof value) < 0)
    return std::unexpected(from_errno(errno));
  return {};
}
} // namespace

void fd_handle::close() noexcept {
  if (fd_ < 0)
    return;
  r_->cancel_fd(fd_);
  ::close(fd_);
  fd_ = -1;
}

void tcp_stream::shutdown_write() {
  if (!h_.valid())
    io::raise_failure(io::error::closed);
  if (::shutdown(h_.fd(), SHUT_WR) < 0)
    io::raise_failure(from_errno(errno));
  write_shut_ = true;
}

void tcp_stream::abort() noexcept {
  if (!h_.valid())
    return;
  // Linger on with a zero timeout: close() then resets the connection (tcp(7)). If the
  // option cannot be set the close is orderly, which is the most a closed socket can do.
  const ::linger reset{.l_onoff = 1, .l_linger = 0};
  (void)set_option(h_.fd(), SOL_SOCKET, SO_LINGER, reset);
  h_.close();
}

io::ipv4_endpoint tcp_stream::peer_endpoint() const noexcept {
  ::sockaddr_in a{};
  ::socklen_t n = sizeof a;
  if (::getpeername(h_.fd(), reinterpret_cast<::sockaddr*>(&a), &n) < 0)
    return {};
  return from_sockaddr(a);
}

io::result<bool> accept_ops::submit(ring& r, table_type::slot& s, const int& fd) noexcept {
  auto e = prep(r, s, IORING_OP_ACCEPT, fd);
  if (!e)
    return std::unexpected(e.error());
  s.payload.addrlen = sizeof s.payload.addr;
  (*e)->addr = reinterpret_cast<std::uint64_t>(&s.payload.addr);
  (*e)->addr2 = reinterpret_cast<std::uint64_t>(&s.payload.addrlen);
  (*e)->accept_flags = SOCK_CLOEXEC;
  // A stream accepted by an abandoned operation must not leak.
  s.payload.on_terminal = [](void* ctx, std::int64_t res) noexcept {
    auto* slot = static_cast<table_type::slot*>(ctx);
    if (res >= 0 && slot->state == io::slot_state::abandoned)
      ::close(static_cast<int>(res));
  };
  s.payload.ctx = &s;
  return false;
}

accept_ops::result_type accept_ops::finish(ring& r, table_type::slot& s) noexcept {
  if (s.result < 0)
    return std::unexpected(from_errno(static_cast<int>(-s.result)));
  return tcp_stream(r, static_cast<int>(s.result)); // options come from the listener
}

io::result<bool> connect_ops::submit(ring& r, table_type::slot& s, const params_type& p) noexcept {
  auto e = prep(r, s, IORING_OP_CONNECT, p.first);
  if (!e)
    return std::unexpected(e.error());
  s.payload.addr = to_sockaddr(p.second);
  (*e)->addr = reinterpret_cast<std::uint64_t>(&s.payload.addr);
  (*e)->off = sizeof s.payload.addr;
  return false;
}

connect_ops::result_type connect_ops::finish(ring&, table_type::slot& s) noexcept {
  if (s.result < 0)
    return std::unexpected(from_errno(static_cast<int>(-s.result)));
  return {};
}

vtr::task<io::outcome<tcp_stream>> connect(ring& r, io::ipv4_endpoint to, io::cancel_token t,
                                           tcp_options o) {
  int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0)
    io::raise_failure(from_errno(errno));
  tcp_stream s(r, fd); // closes the socket on a throw below
  if (o.nodelay) {
    if (auto ok = set_option(fd, IPPROTO_TCP, TCP_NODELAY, 1); !ok)
      io::raise_failure(ok.error());
  }
  // A refused or failed connect throws (detail::raising); canceled and no_buffer_space
  // come back as values.
  auto res = co_await io::slot_awaiter<detail::raising<connect_ops>>(r, vtr::lease{}, {fd, to}, t);
  if (!res)
    co_return std::unexpected(res.error());
  co_return std::move(s);
}

namespace {
io::result<int> make_socket(int type, io::ipv4_endpoint ep, bool reuse,
                            bool reuse_port = false) noexcept {
  int fd = ::socket(AF_INET, type | SOCK_CLOEXEC, 0);
  if (fd < 0)
    return std::unexpected(from_errno(errno));
  if (reuse)
    if (auto ok = set_option(fd, SOL_SOCKET, SO_REUSEADDR, 1); !ok) {
      ::close(fd);
      return std::unexpected(ok.error());
    }
  if (reuse_port) // before bind: every socket bound to the port must set it
    if (auto ok = set_option(fd, SOL_SOCKET, SO_REUSEPORT, 1); !ok) {
      ::close(fd);
      return std::unexpected(ok.error());
    }
  ::sockaddr_in a = to_sockaddr(ep);
  if (::bind(fd, reinterpret_cast<::sockaddr*>(&a), sizeof a) < 0) {
    int e = errno;
    ::close(fd);
    return std::unexpected(from_errno(e));
  }
  return fd;
}
io::ipv4_endpoint local_of(int fd) noexcept {
  ::sockaddr_in a{};
  ::socklen_t n = sizeof a;
  ::getsockname(fd, reinterpret_cast<::sockaddr*>(&a), &n);
  return from_sockaddr(a);
}
} // namespace

tcp_listener tcp_listener::listen(ring& r, io::ipv4_endpoint ep, int backlog,
                                  const tcp_options& o) {
  auto fd = make_socket(SOCK_STREAM, ep, true, o.reuse_port);
  if (!fd)
    io::raise_failure(fd.error());
  tcp_listener listener;
  listener.h_ = fd_handle(r, *fd); // closes the socket on a throw below
  if (o.nodelay) {
    if (auto ok = set_option(*fd, IPPROTO_TCP, TCP_NODELAY, 1); !ok)
      io::raise_failure(ok.error());
  }
  if (::listen(*fd, backlog) < 0)
    io::raise_failure(from_errno(errno));
  return listener;
}

io::ipv4_endpoint tcp_listener::local_endpoint() const noexcept { return local_of(h_.fd()); }

io::result<udp_socket> udp_socket::bind(ring& r, io::ipv4_endpoint ep,
                                        const udp_options& o) noexcept {
  auto fd = make_socket(SOCK_DGRAM, ep, o.reuse_address);
  if (!fd)
    return std::unexpected(fd.error());
  udp_socket s;
  s.h_ = fd_handle(r, *fd); // closes the socket on any failure below
  io::result<void> ok = set_option(*fd, IPPROTO_IP, IP_PKTINFO, 1);
  if (ok && o.broadcast)
    ok = set_option(*fd, SOL_SOCKET, SO_BROADCAST, 1);
  if (ok && !o.multicast_group.is_any()) {
    ::ip_mreqn m{};
    m.imr_multiaddr.s_addr = htonl(o.multicast_group.value);
    m.imr_address.s_addr = htonl(o.multicast_interface.value);
    ok = set_option(*fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, m);
    if (ok)
      ok = set_option(*fd, IPPROTO_IP, IP_MULTICAST_TTL,
                      static_cast<unsigned char>(o.multicast_ttl));
    if (ok)
      ok = set_option(*fd, IPPROTO_IP, IP_MULTICAST_LOOP,
                      static_cast<unsigned char>(o.multicast_loop ? 1 : 0));
    if (ok && !o.multicast_interface.is_any()) {
      ::in_addr ifa{};
      ifa.s_addr = htonl(o.multicast_interface.value);
      ok = set_option(*fd, IPPROTO_IP, IP_MULTICAST_IF, ifa);
    }
  }
  if (!ok)
    return std::unexpected(ok.error());
  return s;
}

// The bound address, as getsockname reports it: INADDR_ANY for a wildcard bind.
io::ipv4_endpoint udp_socket::local_endpoint() const noexcept { return local_of(h_.fd()); }

io::result<void> udp_socket::set_ttl(std::uint8_t ttl) noexcept {
  // 0: the kernel's defaults (IP_TTL -1 is the route's default; multicast TTL 1).
  auto r = set_option(h_.fd(), IPPROTO_IP, IP_TTL, ttl ? int{ttl} : -1);
  if (r)
    r = set_option(h_.fd(), IPPROTO_IP, IP_MULTICAST_TTL,
                   static_cast<unsigned char>(ttl ? ttl : 1));
  return r;
}

io::result<bool> recvmsg_ops::submit(ring& r, table_type::slot& s, const int& fd) noexcept {
  auto e = prep(r, s, IORING_OP_RECVMSG, fd);
  if (!e)
    return std::unexpected(e.error());
  auto& p = s.payload;
  auto spare = s.buffer.spare();
  p.iov.iov_base = spare.data();
  p.iov.iov_len = spare.size();
  p.msg.msg_name = &p.addr;
  p.msg.msg_namelen = sizeof p.addr;
  p.msg.msg_iov = &p.iov;
  p.msg.msg_iovlen = 1;
  p.msg.msg_control = p.control;
  p.msg.msg_controllen = sizeof p.control;
  (*e)->addr = reinterpret_cast<std::uint64_t>(&p.msg);
  (*e)->len = 1;
  (*e)->msg_flags = MSG_TRUNC; // the result is the real datagram length
  return false;
}

recvmsg_ops::result_type recvmsg_ops::finish(ring&, table_type::slot& s) noexcept {
  if (s.result < 0)
    return {std::unexpected(from_errno(static_cast<int>(-s.result))), std::move(s.buffer)};
  auto& p = s.payload;
  io::datagram_info<> info;
  const std::size_t room = p.iov.iov_len;
  const std::size_t n = static_cast<std::size_t>(s.result);
  info.truncated = n > room;
  info.size = info.truncated ? room : n;
  s.buffer.commit(static_cast<std::uint32_t>(info.size));
  info.source = from_sockaddr(p.addr);
  for (::cmsghdr* c = CMSG_FIRSTHDR(&p.msg); c; c = CMSG_NXTHDR(&p.msg, c)) {
    if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO) {
      ::in_pktinfo pi;
      std::memcpy(&pi, CMSG_DATA(c), sizeof pi);
      info.destination = io::ipv4_address{ntohl(pi.ipi_addr.s_addr)};
    }
  }
  return {info, std::move(s.buffer)};
}

io::result<bool> sendmsg_ops::submit(ring& r, table_type::slot& s,
                                     const params_type& prm) noexcept {
  auto e = prep(r, s, IORING_OP_SENDMSG, prm.first);
  if (!e)
    return std::unexpected(e.error());
  auto& p = s.payload;
  auto b = s.buffer.bytes();
  p.addr = to_sockaddr(prm.second);
  p.iov.iov_base = b.data();
  p.iov.iov_len = b.size();
  p.msg.msg_name = &p.addr;
  p.msg.msg_namelen = sizeof p.addr;
  p.msg.msg_iov = &p.iov;
  p.msg.msg_iovlen = 1;
  (*e)->addr = reinterpret_cast<std::uint64_t>(&p.msg);
  (*e)->len = 1;
  (*e)->msg_flags = MSG_NOSIGNAL;
  return false;
}

io::result<io::ipv4_address> interface_address(const char* ifname) noexcept {
  ::ifaddrs* list = nullptr;
  if (::getifaddrs(&list) < 0)
    return std::unexpected(from_errno(errno));
  io::result<io::ipv4_address> r = std::unexpected(io::error::address_unavailable);
  for (auto* i = list; i; i = i->ifa_next)
    if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && std::strcmp(i->ifa_name, ifname) == 0) {
      r = io::ipv4_address{ntohl(reinterpret_cast<::sockaddr_in*>(i->ifa_addr)->sin_addr.s_addr)};
      break;
    }
  ::freeifaddrs(list);
  return r;
}

} // namespace vtr::uring
