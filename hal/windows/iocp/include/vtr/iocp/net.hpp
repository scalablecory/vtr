// Windows sockets over a completion port: TCP streams and listeners, UDP sockets, over IPv4
// and IPv6. They satisfy the async-io byte_stream, stream_listener and datagram_socket
// concepts. Opening, binding and setting options are synchronous calls; connections,
// accepts and all data go through the port.
//
// Each type is a template over its endpoint: `tcp_stream` and `udp_socket` speak IPv4,
// `tcp6_stream` and `udp6_socket` IPv6, dual-stack (an IPv4 peer appears as a mapped
// address, a wildcard port is taken in both families).
//
// Every socket belongs to the port it was made on, which must outlive it; closing or
// destroying one cancels its operations in flight. The contracts of the operations are the
// concepts' (vtr/io/concepts.hpp), and their failures throw as it says (decision 0096), an
// operation pending at close() throwing state_conflict (closed).
#pragma once

#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/io/whole_datagrams.hpp>
#include <vtr/iocp/port.hpp>

namespace vtr::iocp {

namespace detail {
// No codes besides io::is_outcome's stay values (a stream's transfers, connect).
constexpr bool no_more_values(io::error) noexcept { return false; }
// The slot_awaiter policy `Base` whose codes outside `Values` and io::is_outcome throw.
template <class Base, bool (*Values)(io::error) noexcept = &no_more_values>
struct raising : Base {
  static constexpr bool outcome(io::error code) noexcept { return Values(code); }
};
// The error of a slot that completed with a failure: closed rather than canceled when its
// socket was closed under it.
io::error failure_of(const op_slot& slot) noexcept;
} // namespace detail

// Transfers into the lease's spare region (receive) or from its active region (send).
struct transfer_ops : ops_base {
  using result_type = io::completion<std::size_t>;
  static result_type finish(port&, op_slot& slot) noexcept;
  static result_type fail(io::error code, vtr::lease&& buffer) noexcept {
    return {std::unexpected(code), std::move(buffer)};
  }
};
// WSARecv; invalid_argument for a lease with no spare room (it would complete with 0, which
// reads as end of stream).
struct receive_ops : transfer_ops {
  using params_type = socket_handle*;
  static io::result<bool> submit(port& on, op_slot& slot, const params_type& socket) noexcept;
};
// What the send policies take.
struct send_params {
  socket_handle* socket;
  io::write_mode mode;
};
// WSASend of the whole region: Windows takes all of it or fails. With
// io::end the port shuts the write side down once the send succeeded.
struct send_ops : transfer_ops {
  using params_type = send_params;
  static io::result<bool> submit(port& on, op_slot& slot, const send_params& params) noexcept;
};
// The same for io::owned_write_stream: the lease is released when Windows is done with it.
struct owned_send_ops : send_ops {
  static result_type finish(port& on, op_slot& slot) noexcept;
};
// io::gather_write_stream: one WSASend over the lease's gather table, its buffer
// descriptors in the table's scratch.
struct gather_send_ops : transfer_ops {
  using params_type = send_params;
  static io::result<bool> submit(port& on, op_slot& slot, const send_params& params) noexcept;
};

// A connected TCP socket: io::byte_stream, owned and gather writes. Throws as concepts.hpp's
// byte_stream says (the README's Errors).
//
// A write may complete before its bytes leave the machine: Windows copies what fits its
// buffer. A larger write completes when the peer has taken enough of it. One canceled then
// may have sent some of its bytes, and Windows does not say how many: the write reports
// canceled, and every later write throws state_conflict (closed), as after a failed
// write with io::end. Close the stream.
template <io::endpoint E>
class basic_tcp_stream {
public:
  using endpoint_type = E;
  using read_ops = detail::raising<receive_ops>;
  using write_ops = detail::raising<send_ops>;
  using owned_write_ops = detail::raising<owned_send_ops>;
  using gather_write_ops = detail::raising<gather_send_ops>;
  basic_tcp_stream() noexcept = default;
  // Takes a connected socket that is attached to `on` (port::attach).
  basic_tcp_stream(port& on, native_socket socket) noexcept : socket_(on, socket) {}
  explicit basic_tcp_stream(socket_handle socket) noexcept : socket_(std::move(socket)) {}

  io::slot_awaiter<read_ops> read(vtr::lease buffer, io::cancel_token token = {}) noexcept {
    return {socket_.owner(), std::move(buffer), &socket_, token};
  }
  // The mode: io::flush is io::write (Windows does not hold our bytes back).
  io::slot_awaiter<write_ops> write(vtr::lease buffer, io::cancel_token token = {},
                                    io::write_mode mode = io::write) noexcept {
    return {socket_.owner(), std::move(buffer), {&socket_, mode}, token};
  }
  io::slot_awaiter<owned_write_ops> write_owned(vtr::lease buffer, io::cancel_token token = {},
                                                io::write_mode mode = io::write) noexcept {
    return {socket_.owner(), std::move(buffer), {&socket_, mode}, token};
  }
  io::slot_awaiter<gather_write_ops> write_gather(vtr::lease buffer, io::cancel_token token = {},
                                                  io::write_mode mode = io::write) noexcept {
    return {socket_.owner(), std::move(buffer), {&socket_, mode}, token};
  }
  // Ends the write side now; repeating it does nothing.
  // Throws: state_conflict (closed) on a closed stream or after a write was canceled in
  // part; what shutdown's error maps to (state_conflict (not_connected) for a connection
  // the peer already reset).
  void shutdown_write();
  void close() noexcept { socket_.close(); }
  // io::abortable_stream: a close that resets the connection and drops what Windows still
  // holds. A no-op once closed.
  void abort() noexcept;
  [[nodiscard]] native_socket socket() const noexcept { return socket_.socket(); }
  // Gives the connection up to another owner (vtr::rio); no operation may be in flight.
  [[nodiscard]] socket_handle release() noexcept { return std::move(socket_); }
  // For receive.hpp's stream, whose operations are on the same socket.
  [[nodiscard]] socket_handle& handle() noexcept { return socket_; }
  // The peer's address, unspecified once the connection is gone.
  [[nodiscard]] endpoint_type peer_endpoint() const noexcept;
  [[nodiscard]] endpoint_type local_endpoint() const noexcept;

private:
  socket_handle socket_;
};
using tcp_stream = basic_tcp_stream<io::ipv4_endpoint>;
using tcp6_stream = basic_tcp_stream<io::ipv6_endpoint>;

// Options for TCP sockets. Nagle's algorithm is on by default, as in Windows.
struct tcp_options {
  bool nodelay = false; // TCP_NODELAY, on a listener's accepted streams too
  // Sockets made for Registered I/O (WSA_FLAG_REGISTERED_IO), a listener's accepted ones
  // too: vtr::rio takes such a stream over. This stream's own transfers fail on it.
  bool registered_io = false;
};

// What the accept policy takes; the options are the listener's.
struct accept_params {
  socket_handle* listener;
  bool v6;
  tcp_options options;
};
// AcceptEx: the socket of the next stream is opened first, attached to the port, and
// becomes a stream when a connection arrives.
struct accept_base : ops_base {
  using params_type = accept_params;
  static io::result<bool> submit(port& on, op_slot& slot, const accept_params& params) noexcept;
};
// The accept policy for `E`'s listener: a stream, or a value (a listener's accept_ops).
template <io::endpoint E>
struct accept_ops : accept_base {
  using result_type = io::result<basic_tcp_stream<E>>;
  static result_type finish(port& on, op_slot& slot) noexcept {
    if (slot.result < 0)
      return std::unexpected(detail::failure_of(slot));
    return basic_tcp_stream<E>(on, std::exchange(slot.payload.accepted, no_socket));
  }
  static result_type fail(io::error code, vtr::lease&&) noexcept { return std::unexpected(code); }
};

// A listening TCP socket: io::stream_listener.
template <io::endpoint E>
class basic_tcp_listener {
public:
  using stream_type = basic_tcp_stream<E>;
  using endpoint_type = E;
  // The values are io::is_accept_outcome's (closed for a listener closed before or during
  // the accept; no_descriptors when no socket could be opened); anything else throws
  // io_failure.
  using accept_ops = detail::raising<iocp::accept_ops<E>, &io::is_accept_outcome>;
  basic_tcp_listener() noexcept = default;
  // Binds and listens, the port held exclusively (SO_EXCLUSIVEADDRUSE: without it another
  // program may bind the same port and take its connections). Port 0 picks one.
  // `backlog`: how many connections may wait for an accept, up to 65,535, and more is taken as
  // that. Windows' own `listen` gives 200 to whoever asks for more, with SOMAXCONN too; this
  // asks in the form that gets them (SOMAXCONN_HINT). Those beyond it are refused, and Windows
  // tries them again for two seconds.
  // Throws: state_conflict (address_in_use) for a port taken; invalid_argument
  // (address_unavailable) for an address not ours; out_of_space when Windows finds no port
  // for port 0 in several tries; io_failure for the rest.
  static basic_tcp_listener listen(port& on, const E& ep, int backlog = 128,
                                   const tcp_options& options = {});

  io::slot_awaiter<accept_ops> accept(io::cancel_token token = {}) noexcept {
    return {socket_.owner(),
            vtr::lease{},
            {&socket_, std::is_same_v<E, io::ipv6_endpoint>, options_},
            token};
  }
  [[nodiscard]] endpoint_type local_endpoint() const noexcept;
  void close() noexcept { socket_.close(); }
  // The port's (port::descriptor_freed): what io::accept_loop waits for after
  // no_descriptors.
  [[nodiscard]] io::cancel_token descriptor_freed() noexcept {
    return socket_.owner().descriptor_freed();
  }

private:
  socket_handle socket_;
  tcp_options options_; // for the accepted streams
};
using tcp_listener = basic_tcp_listener<io::ipv4_endpoint>;
using tcp6_listener = basic_tcp_listener<io::ipv6_endpoint>;

// Active open through ConnectEx. Values: canceled, no_buffer_space.
// Throws: connection_failure (connection_refused, timed_out, network_unreachable,
// host_unreachable, connection_reset); invalid_argument (address_unavailable); out_of_space
// when Windows finds no port of ours in several tries; state_conflict (address_in_use) when
// the one it found was last used with this peer moments ago; io_failure for the rest. Windows
// goes on trying a refused connection, so connection_refused takes about two seconds: a server
// of this computer whose backlog is full refuses too, and is reached by trying again.
vtr::task<io::outcome<tcp_stream>> connect(port& on, io::ipv4_endpoint to,
                                           io::cancel_token token = {}, tcp_options options = {});
vtr::task<io::outcome<tcp6_stream>> connect(port& on, io::ipv6_endpoint to,
                                            io::cancel_token token = {}, tcp_options options = {});

// What the datagram receive policy takes.
struct receive_message_params {
  socket_handle* socket;
  bool v6;
};
// WSARecvMsg into the lease's spare room, for either family.
struct receive_message_base : ops_base {
  using params_type = receive_message_params;
  static io::result<bool> submit(port& on, op_slot& slot, const params_type& params) noexcept;
};
// The receive policy for `E`'s socket: the datagram's size, source and destination.
template <io::endpoint E>
struct receive_message_ops : receive_message_base {
  using result_type = io::completion<io::datagram_info<E>>;
  static result_type finish(port&, op_slot& slot) noexcept;
  static result_type fail(io::error code, vtr::lease&& buffer) noexcept {
    return {std::unexpected(code), std::move(buffer)};
  }
};
// What the datagram send policy takes.
struct send_message_params {
  socket_handle* socket;
  socket_address to;
};
// WSASendTo of the lease's bytes as one datagram.
struct send_message_ops : transfer_ops {
  using params_type = send_message_params;
  static io::result<bool> submit(port& on, op_slot& slot, const params_type& params) noexcept;
};

// Options for udp_socket::bind, each set before the socket is returned.
struct udp_options {
  bool reuse_address = false; // SO_REUSEADDR: share the port with sockets that do the same
  bool broadcast = false;     // SO_BROADCAST
  // Multicast (when multicast_group is not any): join the group on the interface with the
  // address multicast_interface, which multicast sends also leave by (any: Windows chooses
  // both), and set the TTL of multicast sends.
  io::ipv4_address multicast_group{};
  io::ipv4_address multicast_interface{};
  std::uint8_t multicast_ttl = 1;
  // Whether this socket receives what this machine sends to the group, by any program. On
  // Linux the option is the sender's: there, false keeps its sends from the machine's own
  // receivers; here they get them all the same.
  bool multicast_loop = true;
  bool registered_io = false; // as tcp_options': for vtr::rio's datagram socket
  // Receives end with what ICMP said of earlier datagrams, whichever peer they went to
  // (Linux's IP_RECVERR). Off, as on Linux: any host can send such errors, and a server's
  // loop that waits after each failure would answer its other clients late.
  bool report_unreachable = false;
  // The socket shares the port with those that name other processors of the computer, counted
  // from 0 over all its groups (SIO_CPU_AFFINITY): Linux's SO_REUSEPORT, of a kind. Windows
  // gives each sender to one processor by a hash of the addresses, wherever sender and receiver
  // run, and the first socket has the senders of all processors that no socket names; so there is
  // one for each processor, of which a core may have several. Any program that names one gets
  // in, without a word to the first: a program that is to find out whether another one has the
  // port binds it once without this. Not with reuse_address.
  std::optional<std::uint16_t> processor{};
};
// The same for udp6_socket::bind.
struct udp6_options {
  bool reuse_address = false;               // as udp_options'
  bool registered_io = false;               // as udp_options'
  bool report_unreachable = false;          // as udp_options'
  std::optional<std::uint16_t> processor{}; // as udp_options'
};

// A bound UDP socket: io::datagram_socket. Received datagrams carry their destination
// address.
template <io::endpoint E>
class basic_udp_socket {
public:
  using endpoint_type = E;
  using options_type =
      std::conditional_t<std::is_same_v<E, io::ipv4_endpoint>, udp_options, udp6_options>;
  // The values are io::is_datagram_outcome's: canceled, no_buffer_space, and what ICMP
  // reported (connection_refused for a port unreachable), on a socket with
  // report_unreachable or for a send with no route. Anything else throws:
  // invalid_argument (message_too_long) for a datagram larger than UDP carries;
  // state_conflict (closed) pending at close() or after it; io_failure for the rest.
  using recv_ops = detail::raising<receive_message_ops<E>, &io::is_datagram_outcome>;
  using send_ops = detail::raising<send_message_ops, &io::is_datagram_outcome>;
  basic_udp_socket() noexcept = default;
  // Binds to `ep` with the options, holding the port exclusively unless reuse_address or
  // processor says otherwise. Port 0 picks one at random (SO_RANDOMIZE_PORT; RFC 6056).
  // Throws: state_conflict (address_in_use) for an endpoint taken; invalid_argument
  // (address_unavailable) for an address not ours; out_of_space when Windows finds no port
  // for port 0 in several tries; io_failure for the rest. The socket is closed when one is
  // thrown.
  static basic_udp_socket bind(port& on, const E& ep, const options_type& options = {});

  // Let one coroutine receive: more receives waiting at once make each datagram dearer (the
  // README, "Known hazards"). What arrives in between waits in the socket's buffer.
  io::slot_awaiter<recv_ops> receive_from(vtr::lease buffer, io::cancel_token token = {}) noexcept {
    return {socket_.owner(),
            std::move(buffer),
            {&socket_, std::is_same_v<E, io::ipv6_endpoint>},
            token};
  }
  io::slot_awaiter<send_ops> send_to(vtr::lease buffer, const E& to,
                                     io::cancel_token token = {}) noexcept {
    return {socket_.owner(), std::move(buffer), {&socket_, to_native(to)}, token};
  }
  [[nodiscard]] endpoint_type local_endpoint() const noexcept;
  // The IP TTL (IPv6 hop limit) of unicast and multicast datagrams; 0 restores Windows'
  // defaults.
  // Throws: state_conflict (closed) on a closed socket; what setsockopt's error maps to.
  void set_ttl(std::uint8_t ttl);
  // io::whole_datagram_socket's, for the families that it has (IP_PMTUDISC_PROBE: what Windows
  // has heard of a path's size by ICMP is not asked). False on a Windows without that option.
  bool never_fragment() noexcept;
  void close() noexcept { socket_.close(); }
  [[nodiscard]] native_socket socket() const noexcept { return socket_.socket(); }
  // For a policy of another component's (io::slot_awaiter) that is made of the ones above.
  [[nodiscard]] socket_handle& handle() noexcept { return socket_; }

private:
  socket_handle socket_;
};
using udp_socket = basic_udp_socket<io::ipv4_endpoint>;
using udp6_socket = basic_udp_socket<io::ipv6_endpoint>;

static_assert(io::converted_stream<tcp_stream> && io::converted_stream<tcp6_stream>);
static_assert(io::owned_write_stream<tcp_stream> && io::gather_write_stream<tcp_stream>);
static_assert(io::abortable_stream<tcp_stream>);
static_assert(io::stream_listener<tcp_listener> && io::stream_listener<tcp6_listener>);
static_assert(io::datagram_socket<udp_socket> && io::datagram_socket<udp6_socket>);
static_assert(io::whole_datagram_socket<udp_socket> && io::whole_datagram_socket<udp6_socket>);

// Fresh UDP sockets, one per DNS query (`dns::socket_source`), each on a port that says
// nothing of the next one's (RFC 5452 10). Throws as basic_udp_socket::bind.
template <io::endpoint E>
struct basic_udp_socket_source {
  using socket_type = basic_udp_socket<E>;
  port* on;  // the port the sockets are made on; must outlive them
  E local{}; // the address they are bound to, any by default; its port stays 0
  socket_type open() { return socket_type::bind(*on, local); }
};
using udp_socket_source = basic_udp_socket_source<io::ipv4_endpoint>;
using udp6_socket_source = basic_udp_socket_source<io::ipv6_endpoint>;
// TCP connections to a server, for a resolver's retry of a truncated answer
// (`dns::stream_source`, RFC 7766). Throws as connect.
template <io::endpoint E>
struct basic_tcp_stream_source {
  using stream_type = basic_tcp_stream<E>;
  using endpoint_type = E;
  port* on; // as basic_udp_socket_source's
  vtr::task<io::outcome<stream_type>> connect(E to, io::cancel_token token) {
    return iocp::connect(*on, to, token);
  }
};
using tcp_stream_source = basic_tcp_stream_source<io::ipv4_endpoint>;
using tcp6_stream_source = basic_tcp_stream_source<io::ipv6_endpoint>;

} // namespace vtr::iocp
