// Kernel sockets over IPv6 (sockaddr_in6), dual-stack: TCP streams, listeners and connect,
// and UDP sockets, with io::ipv6_endpoint endpoints. Every socket is AF_INET6 with
// IPV6_V6ONLY off, so it carries IPv4 as well, with IPv4-mapped addresses (::ffff:a.b.c.d,
// RFC 4291 2.5.5.2), as the native stack's dual-stack sockets do (`net::tcp6_listener`,
// `net::udp6_socket`): a listener or socket bound to the unspecified address takes the port
// in both families and sees IPv4 peers mapped; connect and send_to a mapped address go over
// IPv4. Bound to an IPv6 address (::1), a socket serves that address alone.
//
// Everything else is net.hpp's: the ring ownership, cancellation and close, the converted
// failures (decision 0096) and their codes are the IPv4 types'. Sources: ipv6(7), tcp(7),
// udp(7) and RFC 3493 5.3 (IPV6_V6ONLY), RFC 3542 6.1 (IPV6_RECVPKTINFO).
#pragma once

#include <utility>
#include <vtr/uring/net.hpp>

namespace vtr::uring {

// Conversions between the portable endpoint and the kernel's (network byte order). The
// scope id is 0: one interface, so a link-local address needs no zone (io::ipv6_address).
::sockaddr_in6 to_sockaddr(const io::ipv6_endpoint& ep) noexcept;
io::ipv6_endpoint from_sockaddr(const ::sockaddr_in6& address) noexcept;

// A connected kernel TCP socket of the IPv6 family: tcp_stream's operations, endpoints as
// io::ipv6_endpoint (an IPv4 connection's mapped).
class tcp6_stream : private tcp_stream {
public:
  using endpoint_type = io::ipv6_endpoint;
  using tcp_stream::gather_write_ops;
  using tcp_stream::owned_write_ops;
  using tcp_stream::read_ops;
  using tcp_stream::write_ops;
  tcp6_stream() noexcept = default;
  tcp6_stream(ring& owner, int fd) noexcept : tcp_stream(owner, fd) {}

  using tcp_stream::abort;
  using tcp_stream::close;
  using tcp_stream::fd;
  using tcp_stream::read;
  using tcp_stream::set_zero_copy;
  using tcp_stream::shutdown_write;
  using tcp_stream::write;
  using tcp_stream::write_gather;
  using tcp_stream::write_owned;
  // The peer's address and port (getpeername), unspecified once closed or reset.
  [[nodiscard]] endpoint_type peer_endpoint() const noexcept;
  // The local address and port the connection uses (getsockname).
  [[nodiscard]] endpoint_type local_endpoint() const noexcept;
};
static_assert(io::converted_stream<tcp6_stream>);
static_assert(io::owned_write_stream<tcp6_stream>);
static_assert(io::gather_write_stream<tcp6_stream>);
static_assert(io::abortable_stream<tcp6_stream>);

// The slot_awaiter policies of tcp6_listener::accept and connect to an IPv6 endpoint:
// accept_ops's and connect_ops's, with the IPv6 stream and address.
struct accept6_ops : accept_ops {
  using result_type = io::result<tcp6_stream>;
  static result_type finish(ring& owner, table_type::slot& slot) noexcept;
  static result_type fail(io::error code, vtr::lease&&) noexcept { return std::unexpected(code); }
};
// connect_ops with an IPv6 address (in the slot's addr6).
struct connect6_ops : connect_ops {
  using params_type = std::pair<int, io::ipv6_endpoint>;
  static io::result<bool> submit(ring& owner, table_type::slot& slot,
                                 const params_type& params) noexcept;
};

// A listening dual-stack kernel TCP socket: io::stream_listener over io::ipv6_endpoint.
class tcp6_listener {
public:
  using stream_type = tcp6_stream;
  using endpoint_type = io::ipv6_endpoint;
  // accept's values and throws are tcp_listener's.
  using accept_ops = detail::raising<accept6_ops, &io::is_accept_outcome>;
  // Binds and listens as tcp_listener::listen (SO_REUSEADDR, the options), with
  // IPV6_V6ONLY off: the unspecified address takes the port in both families.
  // Throws: as tcp_listener::listen; state_conflict (address_in_use) when either family's
  // port is taken.
  static tcp6_listener listen(ring& owner, const io::ipv6_endpoint& ep, int backlog = 128,
                              const tcp_options& options = {});

  io::slot_awaiter<accept_ops> accept(io::cancel_token token = {}) noexcept {
    return {h_.owner(), vtr::lease{}, h_.fd(), token};
  }
  // The bound address (unspecified for a wildcard bind) and port.
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept;
  void close() noexcept { h_.close(); }
  // As tcp_listener's.
  [[nodiscard]] io::cancel_token descriptor_freed() noexcept {
    return h_.owner().descriptor_freed();
  }
  [[nodiscard]] int fd() const noexcept { return h_.fd(); }
  [[nodiscard]] ring& owner() const noexcept { return h_.owner(); }

private:
  fd_handle h_;
};
static_assert(io::stream_listener<tcp6_listener>);

// Active open over IPv6 (a mapped `to` over IPv4): an AF_INET6 socket with the options, then
// IORING_OP_CONNECT. Values and throws as connect's to an IPv4 endpoint.
vtr::task<io::outcome<tcp6_stream>> connect(ring& owner, io::ipv6_endpoint to,
                                            io::cancel_token token = {}, tcp_options options = {});

// The slot_awaiter policies of udp6_socket's receive_from and send_to: recvmsg_ops's and
// sendmsg_ops's, with IPv6 endpoints and the destination from IPV6_PKTINFO.
struct recvmsg6_ops : recvmsg_ops {
  using result_type = io::completion<io::datagram_info<io::ipv6_endpoint>>;
  static result_type finish(ring& owner, table_type::slot& slot) noexcept;
  static result_type fail(io::error code, vtr::lease&& buffer) noexcept {
    return {std::unexpected(code), std::move(buffer)};
  }
};
// sendmsg_ops to an IPv6 address (in the slot's addr6).
struct sendmsg6_ops : sendmsg_ops {
  using params_type = std::pair<int, io::ipv6_endpoint>;
  static io::result<bool> submit(ring& owner, table_type::slot& slot,
                                 const params_type& params) noexcept;
};

// Options for udp6_socket::bind, each set before the socket is returned.
struct udp6_options {
  bool reuse_address = false; // SO_REUSEADDR
  bool reuse_port = false;    // SO_REUSEPORT, as udp_options'
};

// A bound dual-stack kernel UDP socket: io::datagram_socket over io::ipv6_endpoint,
// converted (decision 0096). Received datagrams carry their destination address
// (IPV6_RECVPKTINFO; an IPv4 datagram's mapped). Values and throws are udp_socket's.
class udp6_socket {
public:
  using endpoint_type = io::ipv6_endpoint;
  using recv_ops = detail::raising<recvmsg6_ops, &io::is_datagram_outcome>;
  using send_ops = detail::raising<sendmsg6_ops, &io::is_datagram_outcome>;
  static constexpr bool sends_together = true; // as udp_socket's
  udp6_socket() noexcept = default;
  // Binds to `ep` (port 0: an ephemeral port) with IPV6_V6ONLY off and the options.
  // Throws: as udp_socket::bind; state_conflict (address_in_use) when either family's port
  // is taken. The socket is closed when one is thrown.
  static udp6_socket bind(ring& owner, const io::ipv6_endpoint& ep,
                          const udp6_options& options = {});

  io::slot_awaiter<recv_ops> receive_from(vtr::lease buffer, io::cancel_token token = {}) noexcept {
    return {h_.owner(), std::move(buffer), h_.fd(), token};
  }
  io::slot_awaiter<send_ops> send_to(vtr::lease buffer, io::ipv6_endpoint to,
                                     io::cancel_token token = {}) noexcept {
    return {h_.owner(), std::move(buffer), {h_.fd(), to}, token};
  }
  // What has already come (io::waiting_datagram_socket).
  std::size_t receive_waiting(std::span<io::waiting_datagram<endpoint_type>> into) noexcept {
    return detail::take_waiting(h_.fd(), into);
  }
  // The bound address (unspecified for a wildcard bind) and port.
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept;
  // io::whole_datagram_socket's, for both families.
  bool never_fragment() noexcept { return uring::never_fragment(h_.fd()); }
  void close() noexcept { h_.close(); }
  [[nodiscard]] int fd() const noexcept { return h_.fd(); }

private:
  fd_handle h_;
};
static_assert(io::whole_datagram_socket<udp6_socket>);
static_assert(io::datagram_socket<udp6_socket>);
static_assert(io::waiting_datagram_socket<udp6_socket>);
static_assert(io::together_datagram_socket<udp6_socket>);

// Fresh dual-stack UDP sockets on ephemeral ports, one per DNS query (dns::socket_source):
// a resolver over them asks IPv6 servers and IPv4 ones at their mapped addresses, as
// net.hpp's udp_socket_source does over IPv4 alone. Throws as udp6_socket::bind.
struct udp6_socket_source {
  using socket_type = udp6_socket;
  ring* owner; // the ring the sockets are made on; must outlive them
  udp6_socket open() { return udp6_socket::bind(*owner, {io::ipv6_address::any(), 0}); }
};
// Dual-stack TCP connections (dns::stream_source; dns::connector over IPv6 endpoints, an
// IPv4 server at its mapped address). Throws as connect above.
struct tcp6_stream_source {
  using stream_type = tcp6_stream;
  using endpoint_type = io::ipv6_endpoint;
  ring* owner; // as udp6_socket_source's
  vtr::task<io::outcome<tcp6_stream>> connect(io::ipv6_endpoint to, io::cancel_token token) {
    return uring::connect(*owner, to, token);
  }
};

} // namespace vtr::uring
