// Kernel sockets over io_uring: TCP streams and listeners, UDP sockets. They satisfy the
// async-io byte_stream, stream_listener and datagram_socket concepts. Socket creation,
// binding and option setting are synchronous system calls; all data transfer goes through
// the ring.
//
// Every socket belongs to the ring it was made on, which must outlive it; closing or
// destroying one cancels its operations in flight (fd_handle::close). The contracts of the
// operations are the concepts' (vtr/io/concepts.hpp); errors are errno mapped by
// from_errno.
#pragma once

#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/uring/ring.hpp>

namespace vtr::uring {

// Conversions between the portable endpoint and the kernel's (network byte order).
::sockaddr_in to_sockaddr(io::ipv4_endpoint ep) noexcept;
io::ipv4_endpoint from_sockaddr(const ::sockaddr_in& a) noexcept;

// Owns a file descriptor and the ring it is used with.
class fd_handle {
public:
  fd_handle() noexcept = default;
  fd_handle(ring& r, int fd) noexcept : r_(&r), fd_(fd) {}
  fd_handle(fd_handle&& o) noexcept : r_(o.r_), fd_(std::exchange(o.fd_, -1)) {}
  fd_handle& operator=(fd_handle&& o) noexcept {
    if (this != &o) {
      close();
      r_ = o.r_;
      fd_ = std::exchange(o.fd_, -1);
    }
    return *this;
  }
  ~fd_handle() { close(); }
  // Cancels operations still using the descriptor (they complete with an error), then
  // closes it.
  void close() noexcept;
  [[nodiscard]] int fd() const noexcept { return fd_; }
  [[nodiscard]] ring& owner() const noexcept { return *r_; }
  [[nodiscard]] bool valid() const noexcept { return fd_ >= 0; }

private:
  ring* r_ = nullptr; // kept after a move or close: owner() stays usable
  int fd_ = -1;       // -1 once closed or moved from
};

// A connected kernel TCP socket: io::byte_stream, owned and gather writes.
class tcp_stream {
public:
  using endpoint_type = io::ipv4_endpoint;
  tcp_stream() noexcept = default;
  tcp_stream(ring& r, int fd) noexcept : h_(r, fd) {}

  io::slot_awaiter<recv_ops> read(vtr::lease l, io::cancel_token t = {}) noexcept {
    return {h_.owner(), std::move(l), h_.fd(), t};
  }
  // The option (decision 0027): flush is none (the kernel does not hold our bytes);
  // flush_and_shutdown_write links IORING_OP_SHUTDOWN after a whole-region send. Writes
  // after a shutdown (either form, issued) fail with invalid_argument, including after a
  // flush_and_shutdown_write that failed once submitted: its output is not resumable,
  // close the stream. One that was never submitted (canceled before, no slot or SQE)
  // leaves the stream writable, as the native stack's does.
  io::slot_awaiter<send_ops> write(vtr::lease l, io::cancel_token t = {},
                                   io::write_option o = io::write_option::none) noexcept {
    return {h_.owner(), std::move(l), params(o), t};
  }
  // Owned writes as zero-copy sends (IORING_OP_SEND_ZC, Linux 6.0) where the kernel has
  // them: the pages are sent from the lease, which is released when the kernel's
  // notification says it is done with them (later than an ordinary send's completion).
  // Off by default: it pays for large sends, costs a second completion per send, and a
  // send with a linked shutdown stays ordinary. Without the opcode, ordinary sends.
  void set_zero_copy(bool on) noexcept { zero_copy_ = on; }
  // io::owned_write_stream: the kernel takes the whole region, then the lease is released.
  io::slot_awaiter<send_all_ops> write_owned(vtr::lease l, io::cancel_token t = {},
                                             io::write_option o = io::write_option::none) noexcept {
    return {h_.owner(), std::move(l), params(o), t};
  }
  // io::gather_write_stream: the gather table's ranges in one sendmsg.
  io::slot_awaiter<gather_send_ops>
  write_gather(vtr::lease l, io::cancel_token t = {},
               io::write_option o = io::write_option::none) noexcept {
    return {h_.owner(), std::move(l), params(o), t};
  }
  // shutdown(SHUT_WR) now, synchronously; later writes fail with invalid_argument.
  io::result<void> shutdown_write() noexcept;
  void close() noexcept { h_.close(); }
  // io::abortable_stream: SO_LINGER with a zero timeout, then close: the kernel sends a
  // reset and drops what it still holds. Synchronous; a no-op once closed.
  void abort() noexcept;
  [[nodiscard]] int fd() const noexcept { return h_.fd(); }
  [[nodiscard]] endpoint_type peer_endpoint() const noexcept;

private:
  send_params params(io::write_option o) noexcept {
    return {h_.fd(), o, write_shut_, zero_copy_, &write_shut_};
  }
  fd_handle h_;
  // Writes are shut down: set by shutdown_write and by a submitted
  // flush_and_shutdown_write (through send_params::shut_on_submit).
  bool write_shut_ = false;
  bool zero_copy_ = false; // set_zero_copy
};
static_assert(io::owned_write_stream<tcp_stream>);
static_assert(io::gather_write_stream<tcp_stream>);
static_assert(io::abortable_stream<tcp_stream>);

// The slot_awaiter policies of tcp_listener::accept (IORING_OP_ACCEPT) and connect
// (IORING_OP_CONNECT).
struct accept_ops : ops_base {
  using params_type = int;
  using result_type = io::result<tcp_stream>;
  static io::result<bool> submit(ring& r, table_type::slot& s, const int& fd) noexcept;
  static result_type finish(ring& r, table_type::slot& s) noexcept;
  static result_type fail(io::error e, vtr::lease&&) noexcept { return std::unexpected(e); }
};

struct connect_ops : ops_base {
  using params_type = std::pair<int, io::ipv4_endpoint>;
  using result_type = io::result<void>;
  static io::result<bool> submit(ring& r, table_type::slot& s, const params_type& p) noexcept;
  static result_type finish(ring& r, table_type::slot& s) noexcept;
  static result_type fail(io::error e, vtr::lease&&) noexcept { return std::unexpected(e); }
};

// Options for TCP sockets. Nagle's algorithm is on by default, as in the kernel and the
// native stack (`tcp::config::nodelay`); `nodelay` turns it off (TCP_NODELAY), so the
// kernel-stack comparison runs both stacks alike.
struct tcp_options {
  bool nodelay = false;
  // SO_REUSEPORT (listeners): several listeners on one port, the kernel spreading new
  // connections over them by flow hash, so each core of a multicore composition accepts
  // on its own (decision 0029).
  bool reuse_port = false;
};

// A listening kernel TCP socket: io::stream_listener.
class tcp_listener {
public:
  using stream_type = tcp_stream;
  using endpoint_type = io::ipv4_endpoint;
  // Binds and listens (SO_REUSEADDR). Port 0 picks an ephemeral port. Accepted streams
  // inherit the options (Linux copies TCP_NODELAY from the listener).
  static io::result<tcp_listener> listen(ring& r, io::ipv4_endpoint ep, int backlog = 128,
                                         const tcp_options& o = {}) noexcept;

  io::slot_awaiter<accept_ops> accept(io::cancel_token t = {}) noexcept {
    return {h_.owner(), vtr::lease{}, h_.fd(), t};
  }
  [[nodiscard]] io::ipv4_endpoint local_endpoint() const noexcept;
  void close() noexcept { h_.close(); }

private:
  fd_handle h_;
};
static_assert(io::stream_listener<tcp_listener>);

// Active open: a socket with the options, then IORING_OP_CONNECT to `to`; the errno of
// the socket or the connect on failure.
vtr::task<io::result<tcp_stream>> connect(ring& r, io::ipv4_endpoint to, io::cancel_token t = {},
                                          tcp_options o = {});

// The slot_awaiter policies of udp_socket's receive_from (IORING_OP_RECVMSG) and send_to
// (IORING_OP_SENDMSG).
struct recvmsg_ops : ops_base {
  using params_type = int;
  using result_type = io::completion<io::datagram_info<>>;
  static io::result<bool> submit(ring& r, table_type::slot& s, const int& fd) noexcept;
  static result_type finish(ring& r, table_type::slot& s) noexcept;
  static result_type fail(io::error e, vtr::lease&& l) noexcept {
    return {std::unexpected(e), std::move(l)};
  }
};
struct sendmsg_ops : ops_base {
  using params_type = std::pair<int, io::ipv4_endpoint>;
  using result_type = io::completion<std::size_t>;
  static io::result<bool> submit(ring& r, table_type::slot& s, const params_type& p) noexcept;
  static result_type finish(ring& r, table_type::slot& s) noexcept {
    return transfer_ops::finish(r, s);
  }
  static result_type fail(io::error e, vtr::lease&& l) noexcept {
    return {std::unexpected(e), std::move(l)};
  }
};

// Options for udp_socket::bind, each set before the socket is returned.
struct udp_options {
  bool reuse_address = false; // SO_REUSEADDR
  bool broadcast = false;     // SO_BROADCAST
  // Multicast (when multicast_group is not any): join the group on the interface with the
  // address multicast_interface, which multicast sends also leave by (any: the kernel
  // chooses both), and set the TTL and loopback of multicast sends.
  io::ipv4_address multicast_group{};
  io::ipv4_address multicast_interface{};
  int multicast_ttl = 1;
  bool multicast_loop = true;
};

// A bound kernel UDP socket: io::datagram_socket. Received datagrams carry their
// destination address (IP_PKTINFO).
class udp_socket {
public:
  using endpoint_type = io::ipv4_endpoint;
  udp_socket() noexcept = default;
  // Binds to `ep` (port 0: an ephemeral port) with the options; the errno of the first
  // call that fails.
  static io::result<udp_socket> bind(ring& r, io::ipv4_endpoint ep,
                                     const udp_options& o = {}) noexcept;

  io::slot_awaiter<recvmsg_ops> receive_from(vtr::lease l, io::cancel_token t = {}) noexcept {
    return {h_.owner(), std::move(l), h_.fd(), t};
  }
  io::slot_awaiter<sendmsg_ops> send_to(vtr::lease l, io::ipv4_endpoint to,
                                        io::cancel_token t = {}) noexcept {
    return {h_.owner(), std::move(l), {h_.fd(), to}, t};
  }
  [[nodiscard]] io::ipv4_endpoint local_endpoint() const noexcept;
  // IP TTL of unicast and multicast datagrams (IP_TTL, IP_MULTICAST_TTL); 0 restores the
  // kernel's defaults.
  io::result<void> set_ttl(std::uint8_t ttl) noexcept;
  void close() noexcept { h_.close(); }
  [[nodiscard]] int fd() const noexcept { return h_.fd(); }

private:
  fd_handle h_;
};
static_assert(io::datagram_socket<udp_socket>);

// Fresh UDP sockets on ephemeral ports, one per DNS query (`dns::socket_source`). The kernel
// picks each port at random (bind to port 0), so one query's port says nothing of the next
// (RFC 5452 10).
struct udp_socket_source {
  using socket_type = udp_socket;
  ring* r; // the ring the sockets are made on; must outlive them
  io::result<udp_socket> open() noexcept {
    return udp_socket::bind(*r, {io::ipv4_address::any(), 0});
  }
};
// TCP connections to a server, for a resolver's retry of a truncated answer
// (`dns::stream_source`, RFC 7766).
struct tcp_stream_source {
  using stream_type = tcp_stream;
  using endpoint_type = io::ipv4_endpoint;
  ring* r; // as udp_socket_source's
  vtr::task<io::result<tcp_stream>> connect(io::ipv4_endpoint to, io::cancel_token t) {
    return uring::connect(*r, to, t);
  }
};

// The first IPv4 address of a named interface (for compositions where the OS owns
// addressing).
io::result<io::ipv4_address> interface_address(const char* ifname) noexcept;

} // namespace vtr::uring
