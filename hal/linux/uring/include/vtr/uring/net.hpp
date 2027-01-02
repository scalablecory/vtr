// Kernel sockets over io_uring: TCP streams and listeners, UDP sockets. They satisfy the
// async-io byte_stream, stream_listener and datagram_socket concepts. Socket creation,
// binding and option setting are synchronous system calls; all data transfer goes through
// the ring.
//
// Every socket belongs to the ring it was made on, which must outlive it; closing or
// destroying one cancels its operations in flight (fd_handle::close). The contracts of the
// operations are the concepts' (vtr/io/concepts.hpp); errors are errno mapped by
// from_errno. The sockets are converted (decision 0096): their failures throw as
// concepts.hpp says, an operation pending at close() throwing state_conflict (closed).
// vtr/uring/legacy.hpp gives them the old form for callers not yet converted.
#pragma once

#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/io/sends_together.hpp>
#include <vtr/io/whole_datagrams.hpp>
#include <vtr/uring/never_fragment.hpp>
#include <vtr/uring/ring.hpp>
#include <vtr/uring/waiting.hpp>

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
  // Cancels operations still using the descriptor (they complete with an error) and has
  // the ring close it, at once or after their terminal completions (ring::close_fd).
  void close() noexcept;
  // Gives the descriptor up without closing it (-1 when there is none); the caller then
  // owns it. Only with no operation in flight on it.
  [[nodiscard]] int release() noexcept { return std::exchange(fd_, -1); }
  [[nodiscard]] int fd() const noexcept { return fd_; }
  [[nodiscard]] ring& owner() const noexcept { return *r_; }
  [[nodiscard]] bool valid() const noexcept { return fd_ >= 0; }

private:
  ring* r_ = nullptr; // kept after a move or close: owner() stays usable
  int fd_ = -1;       // -1 once closed or moved from
};

namespace detail {
// No codes besides io::is_outcome's stay values (a stream's transfers, connect).
constexpr bool no_more_values(io::error) noexcept { return false; }
// The status of a completion, or an outcome itself.
template <class T>
io::outcome<T>& status_of(io::completion<T>& c) noexcept {
  return c.status;
}
template <class T>
io::outcome<T>& status_of(io::outcome<T>& value) noexcept {
  return value;
}
// `result` of slot `s`, closed rather than canceled when the operation was canceled
// because its descriptor was closed (fd_handle::close; decision 0096 R10).
template <class R>
R closed_not_canceled(R result, const ring::table_type::slot& s) noexcept {
  if (s.payload.fd_closed) {
    auto& status = status_of(result);
    if (!status && status.error() == io::error::canceled)
      status = std::unexpected(io::error::closed);
  }
  return result;
}
// The converted form of the slot_awaiter policy `Base` (raising_policy): codes outside
// `Values` and io::is_outcome throw, and an operation canceled because its descriptor was
// closed completes as closed (closed_not_canceled).
template <class Base, bool (*Values)(io::error) noexcept = &no_more_values>
struct raising : Base {
  static constexpr bool outcome(io::error code) noexcept { return Values(code); }
  static typename Base::result_type finish(ring& r, ring::table_type::slot& s) noexcept {
    return closed_not_canceled(Base::finish(r, s), s);
  }
};
} // namespace detail

// A connected kernel TCP socket: io::byte_stream, owned and gather writes. Throws as
// concepts.hpp's byte_stream says (the README's Errors).
class tcp_stream {
public:
  using endpoint_type = io::ipv4_endpoint;
  using read_ops = detail::raising<recv_ops>;
  using write_ops = detail::raising<send_ops>;
  using owned_write_ops = detail::raising<send_all_ops>;
  using gather_write_ops = detail::raising<gather_send_ops>;
  tcp_stream() noexcept = default;
  tcp_stream(ring& r, int fd) noexcept : h_(r, fd) {}

  io::slot_awaiter<read_ops> read(vtr::lease l, io::cancel_token t = {}) noexcept {
    return {h_.owner(), std::move(l), h_.fd(), t};
  }
  // The mode: io::more and io::write go to the kernel when the loop sleeps, or one pass later when
  // it doesn't (ring::poll), together with what else was queued. io::flush is submitted, with all
  // that is queued, before the call returns (at the next poll when the kernel has no room), one
  // system call for each. The kernel may hold a short write (Nagle) unless tcp_options::nodelay is
  // set; io::end links IORING_OP_SHUTDOWN after a whole-region send. Writes after a shutdown
  // (either form, issued) throw state_conflict (closed), including after a write with io::end that
  // failed once submitted: its output is not resumable, close the stream. One that was never
  // submitted (canceled before, no slot or SQE) leaves the stream writable, as the native stack's
  // does.
  io::slot_awaiter<write_ops> write(vtr::lease l, io::cancel_token t = {},
                                    io::write_mode o = io::write) noexcept {
    return {h_.owner(), std::move(l), params(o), t};
  }
  // Owned writes as zero-copy sends (IORING_OP_SEND_ZC, Linux 6.0) where the kernel has
  // them: the pages are sent from the lease, which is released when the kernel's
  // notification says it is done with them (later than an ordinary send's completion).
  // Off by default: it pays for large sends, costs a second completion per send, and a
  // send with a linked shutdown stays ordinary. Without the opcode, ordinary sends.
  void set_zero_copy(bool on) noexcept { zero_copy_ = on; }
  // io::owned_write_stream: the kernel takes the whole region, then the lease is released.
  io::slot_awaiter<owned_write_ops> write_owned(vtr::lease l, io::cancel_token t = {},
                                                io::write_mode o = io::write) noexcept {
    return {h_.owner(), std::move(l), params(o), t};
  }
  // io::gather_write_stream: the gather table's ranges in one sendmsg.
  io::slot_awaiter<gather_write_ops> write_gather(vtr::lease l, io::cancel_token t = {},
                                                  io::write_mode o = io::write) noexcept {
    return {h_.owner(), std::move(l), params(o), t};
  }
  // shutdown(SHUT_WR) now, synchronously; later writes throw state_conflict (closed). A write
  // that has not ended may still be on the ring, and then fails: await it first, or end with
  // io::end.
  // Throws: state_conflict (closed) on a closed stream; what shutdown(2)'s errno maps to
  // (state_conflict (not_connected) for a socket the peer already reset).
  void shutdown_write();
  void close() noexcept { h_.close(); }
  // io::abortable_stream: SO_LINGER with a zero timeout, then close: the kernel sends a
  // reset and drops what it still holds. Synchronous; a no-op once closed.
  void abort() noexcept;
  [[nodiscard]] int fd() const noexcept { return h_.fd(); }
  [[nodiscard]] endpoint_type peer_endpoint() const noexcept;
  // Gives up the socket without closing it (to a tcp_exchange_stream); -1 when closed.
  // Only with no operation in flight; the stream is closed afterwards.
  [[nodiscard]] int release() noexcept { return h_.release(); }

private:
  send_params params(io::write_mode o) noexcept {
    return {h_.fd(), o, write_shut_, zero_copy_, &write_shut_};
  }
  fd_handle h_;
  // Writes are shut down: set by shutdown_write and by a submitted write with io::end
  // (through send_params::shut_on_submit).
  bool write_shut_ = false;
  bool zero_copy_ = false; // set_zero_copy
};
static_assert(io::converted_stream<tcp_stream>);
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

// Options for TCP sockets. Nagle's algorithm is on by default, as in the kernel; `nodelay`
// turns it off (TCP_NODELAY), as the native stack has it (`tcp::config::nodelay`): a
// comparison of the two sets it.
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
  // accept's values are io::is_accept_outcome's (closed for a listener closed before or
  // during it; connection_aborted; no_descriptors for EMFILE and ENFILE; no_buffer_space
  // for ENOMEM, ENOBUFS and a slot refused); anything else throws io_failure.
  using accept_ops = detail::raising<uring::accept_ops, &io::is_accept_outcome>;
  // Binds and listens (SO_REUSEADDR). Port 0 picks an ephemeral port. Accepted streams
  // inherit the options (Linux copies TCP_NODELAY from the listener).
  // Throws: state_conflict (address_in_use) for a port taken; invalid_argument
  // (address_unavailable) for an address not ours; io_failure for the rest of socket(2),
  // setsockopt(2), bind(2) and listen(2)'s errors.
  static tcp_listener listen(ring& r, io::ipv4_endpoint ep, int backlog = 128,
                             const tcp_options& o = {});

  io::slot_awaiter<accept_ops> accept(io::cancel_token t = {}) noexcept {
    return {h_.owner(), vtr::lease{}, h_.fd(), t};
  }
  [[nodiscard]] io::ipv4_endpoint local_endpoint() const noexcept;
  void close() noexcept { h_.close(); }
  // The ring's (ring::descriptor_freed): what a wait for a free descriptor waits for
  // (io::accept_loop), since a stream's close may wait for its operations to end.
  [[nodiscard]] io::cancel_token descriptor_freed() noexcept {
    return h_.owner().descriptor_freed();
  }
  // The listening socket and its ring, for multishot_listener only.
  [[nodiscard]] int fd() const noexcept { return h_.fd(); }
  [[nodiscard]] ring& owner() const noexcept { return h_.owner(); }

private:
  fd_handle h_;
};
static_assert(io::stream_listener<tcp_listener>);

// Active open: a socket with the options, then IORING_OP_CONNECT to `to`. Values:
// canceled, no_buffer_space (no SQE).
// Throws: connection_failure (connection_refused, timed_out, network_unreachable,
// host_unreachable, connection_reset); invalid_argument (address_unavailable); io_failure
// for the rest of socket(2), setsockopt(2) and connect(2)'s errors.
vtr::task<io::outcome<tcp_stream>> connect(ring& r, io::ipv4_endpoint to, io::cancel_token t = {},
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
  // SO_REUSEPORT: several sockets on one port, as one for each core. The kernel chooses the
  // socket by a hash of the sender's address and port and the local ones, so each sender stays
  // with one of them until a socket joins or leaves. All must have the option, the first one
  // too, and be the same user's: a program that is to find out whether another one has the port
  // binds it once without the option.
  bool reuse_port = false;
  // Multicast (when multicast_group is not any): join the group on the interface with the
  // address multicast_interface, which multicast sends also leave by (any: the kernel
  // chooses both), and set the TTL and loopback of multicast sends.
  io::ipv4_address multicast_group{};
  io::ipv4_address multicast_interface{};
  int multicast_ttl = 1;
  bool multicast_loop = true;
};

// A bound kernel UDP socket: io::datagram_socket, converted (decision 0096). Received
// datagrams carry their destination address (IP_PKTINFO).
class udp_socket {
public:
  using endpoint_type = io::ipv4_endpoint;
  // The values are io::is_datagram_outcome's: canceled, no_buffer_space (no SQE), and the
  // ICMP-derived connection_refused, host_unreachable and network_unreachable the kernel
  // reports on a socket (a connected one, or one with IP_RECVERR) or for a send with no
  // route. Anything else throws: invalid_argument (message_too_long) for a datagram larger
  // than the kernel takes; state_conflict (closed) pending at close() or after it;
  // io_failure for the rest of the errno values.
  using recv_ops = detail::raising<recvmsg_ops, &io::is_datagram_outcome>;
  using send_ops = detail::raising<sendmsg_ops, &io::is_datagram_outcome>;
  static constexpr bool sends_together = true; // one enter for all (io::together_datagram_socket)
  udp_socket() noexcept = default;
  // Binds to `ep` (port 0: an ephemeral port) with the options.
  // Throws: state_conflict (address_in_use) for an endpoint taken; invalid_argument
  // (address_unavailable) for an address not ours; io_failure for the rest of socket(2),
  // setsockopt(2) and bind(2)'s errors. The socket is closed when one is thrown.
  static udp_socket bind(ring& r, io::ipv4_endpoint ep, const udp_options& o = {});

  io::slot_awaiter<recv_ops> receive_from(vtr::lease l, io::cancel_token t = {}) noexcept {
    return {h_.owner(), std::move(l), h_.fd(), t};
  }
  io::slot_awaiter<send_ops> send_to(vtr::lease l, io::ipv4_endpoint to,
                                     io::cancel_token t = {}) noexcept {
    return {h_.owner(), std::move(l), {h_.fd(), to}, t};
  }
  // What has already come (io::waiting_datagram_socket).
  std::size_t receive_waiting(std::span<io::waiting_datagram<endpoint_type>> into) noexcept {
    return detail::take_waiting(h_.fd(), into);
  }
  [[nodiscard]] io::ipv4_endpoint local_endpoint() const noexcept;
  // IP TTL of unicast and multicast datagrams (IP_TTL, IP_MULTICAST_TTL); 0 restores the
  // kernel's defaults.
  // Throws: state_conflict (closed) on a closed socket; what setsockopt(2)'s errno maps to.
  void set_ttl(std::uint8_t ttl);
  // io::whole_datagram_socket's.
  bool never_fragment() noexcept { return uring::never_fragment(h_.fd()); }
  void close() noexcept { h_.close(); }
  [[nodiscard]] int fd() const noexcept { return h_.fd(); }

private:
  fd_handle h_;
};
static_assert(io::datagram_socket<udp_socket>);
static_assert(io::waiting_datagram_socket<udp_socket>);
static_assert(io::together_datagram_socket<udp_socket>);
static_assert(io::whole_datagram_socket<udp_socket>);

// Fresh UDP sockets on ephemeral ports, one per DNS query (`dns::socket_source`). The kernel
// picks each port at random (bind to port 0), so one query's port says nothing of the next
// (RFC 5452 10). Throws as udp_socket::bind.
struct udp_socket_source {
  using socket_type = udp_socket;
  ring* r; // the ring the sockets are made on; must outlive them
  udp_socket open() { return udp_socket::bind(*r, {io::ipv4_address::any(), 0}); }
};
// TCP connections to a server, for a resolver's retry of a truncated answer
// (`dns::stream_source`, RFC 7766). Throws as uring::connect.
struct tcp_stream_source {
  using stream_type = tcp_stream;
  using endpoint_type = io::ipv4_endpoint;
  ring* r; // as udp_socket_source's
  vtr::task<io::outcome<tcp_stream>> connect(io::ipv4_endpoint to, io::cancel_token t) {
    return uring::connect(*r, to, t);
  }
};

// The first IPv4 address of a named interface (for compositions where the OS owns
// addressing).
io::result<io::ipv4_address> interface_address(const char* ifname) noexcept;

} // namespace vtr::uring
