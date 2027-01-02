// The sockets of a system_network (vtr/net/system_network.hpp): uring's, for a machine that may be
// without IPv6. Their endpoints are io::ipv6_endpoint, with IPv4 addresses mapped.
//
// Where the kernel opens IPv6 sockets, each is one, for both families (vtr/uring/net6.hpp). Where
// it opens none, each is an IPv4 socket: `::` then means every IPv4 address, and an IPv6 address
// fails with system_error::no_ipv6. So does one where the kernel has IPv6 and no address of it, as
// in most containers.
//
// What they return and throw is as uring's sockets say. They belong to the network's ring.
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/uring/net6.hpp>
#include <vtr/uring/ring.hpp>

namespace vtr::net {

// Why a Linux system gives no sockets, or not that one. `too_old` and `left_out` are an
// io_failure, as is `forbidden`; `no_memory` is out_of_space. `no_ipv6` is a connection_failure
// from a connect, and an invalid_argument where an address was to listen at or to send to.
enum class system_error : std::uint8_t {
  left_out,  // the kernel has no io_uring at all
  too_old,   // it has one from before Linux 5.11, or without an operation that is needed
  forbidden, // it has one, and this process may not use it
  no_memory, // it has one, and no memory or descriptor for another ring
  no_ipv6,   // an IPv6 address was given, and the system has none itself
};

constexpr error_list<system_error, 5> errors_of(system_error) noexcept {
  using enum system_error;
  return {"network",
          {{left_out, "no sockets: this system's kernel has no io_uring (Linux 5.1 brought it)"},
           {too_old, "no sockets: this system's kernel is too old (they need Linux 5.11)"},
           {forbidden, "no sockets: io_uring is forbidden here, by a container's rules or by the "
                       "setting kernel.io_uring_disabled"},
           {no_memory, "no sockets: there is no memory or descriptor left for io_uring"},
           {no_ipv6, "this system has no IPv6, and that address needs it"}}};
}
constexpr errc to_errc(system_error code) noexcept {
  switch (code) {
  case system_error::no_memory:
    return errc::no_space;
  case system_error::no_ipv6:
    return errc::network_unreachable;
  default:
    return errc::io_failure;
  }
}

// A connection: uring's, whose endpoints are right over an IPv4 socket too.
class system_stream : public uring::tcp6_stream {
public:
  using uring::tcp6_stream::tcp6_stream;
  // Unspecified once the stream is closed or reset.
  [[nodiscard]] io::ipv6_endpoint peer_endpoint() const noexcept;
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept;
};

namespace detail {

// The slot_awaiter policies of the sockets: uring's for a socket of either family.
struct accept_ops : uring::accept_ops {
  using result_type = io::result<system_stream>;
  static result_type finish(uring::ring& on, table_type::slot& s) noexcept;
  static result_type fail(io::error code, vtr::lease&&) noexcept { return std::unexpected(code); }
};
struct receive_ops : uring::recvmsg6_ops {
  static result_type finish(uring::ring& on, table_type::slot& s) noexcept;
};
struct send_ops : uring::sendmsg6_ops {
  struct params_type {
    int fd;
    bool ipv6; // the socket's family
    io::ipv6_endpoint to;
  };
  static io::result<bool> submit(uring::ring& on, table_type::slot& s,
                                 const params_type& what) noexcept;
  // no_ipv6 where that is why there is no address to send from.
  [[noreturn]] static void raise(io::error code);
};

// Whether the kernel opens IPv6 sockets.
[[nodiscard]] bool opens_ipv6() noexcept;

// Raises the soft limit of this process's descriptors (RLIMIT_NOFILE) to the hard one, at the
// first call in the process. Where that is refused the limit stays, and nothing says so.
void raise_descriptor_limit() noexcept;

// What a system_listener listens with; the caller owns the descriptor. Throws: as its constructor.
[[nodiscard]] int listening_socket(bool ipv6, const io::ipv6_endpoint& at);
// The address of this machine's end of a socket; unspecified when it is closed.
[[nodiscard]] io::ipv6_endpoint bound_to(int fd) noexcept;

} // namespace detail

// A listener for both families, or for IPv4 where there is no IPv6.
class system_listener {
public:
  using stream_type = system_stream;
  using endpoint_type = io::ipv6_endpoint;
  using accept_ops = uring::detail::raising<detail::accept_ops, &io::is_accept_outcome>;

  // As uring::tcp6_listener::listen, with the longest queue that the system allows
  // (net.core.somaxconn) and Nagle's algorithm off for the streams. The first listener of a
  // process raises its limit of descriptors (detail::raise_descriptor_limit). `ipv6`:
  // detail::opens_ipv6(). Throws besides: invalid_argument (no_ipv6).
  system_listener(uring::ring& on, bool ipv6, const io::ipv6_endpoint& at);

  io::slot_awaiter<accept_ops> accept(io::cancel_token stop = {}) noexcept {
    return {socket_.owner(), vtr::lease{}, socket_.fd(), stop};
  }
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept;
  void close() noexcept { socket_.close(); }
  // As uring::tcp_listener's.
  [[nodiscard]] io::cancel_token descriptor_freed() noexcept {
    return socket_.owner().descriptor_freed();
  }
  [[nodiscard]] int fd() const noexcept { return socket_.fd(); }
  [[nodiscard]] uring::ring& owner() const noexcept { return socket_.owner(); }

private:
  uring::fd_handle socket_;
};

// A UDP socket for both families, or for IPv4 where there is no IPv6.
class system_socket {
public:
  using endpoint_type = io::ipv6_endpoint;
  using recv_ops = uring::detail::raising<detail::receive_ops, &io::is_datagram_outcome>;
  using send_ops = uring::detail::raising<detail::send_ops, &io::is_datagram_outcome>;
  static constexpr bool sends_together = true; // as uring's (io::together_datagram_socket)

  // Whether other sockets of this user's programs that say `with_cores` too may have the port
  // (SO_REUSEPORT): the kernel gives each sender to one of them by a hash of both addresses.
  enum class sharing : bool { alone, with_cores };
  // As uring::udp6_socket::bind; `ipv6` and what it throws besides as system_listener's.
  system_socket(uring::ring& on, bool ipv6, const io::ipv6_endpoint& at,
                sharing who = sharing::alone);

  io::slot_awaiter<recv_ops> receive_from(vtr::lease buffer, io::cancel_token stop = {}) noexcept {
    return {socket_.owner(), std::move(buffer), socket_.fd(), stop};
  }
  // Throws besides: invalid_argument (no_ipv6).
  io::slot_awaiter<send_ops> send_to(vtr::lease buffer, const io::ipv6_endpoint& to,
                                     io::cancel_token stop = {}) noexcept {
    return {socket_.owner(), std::move(buffer), {socket_.fd(), ipv6_, to}, stop};
  }
  // What has already come (io::waiting_datagram_socket).
  std::size_t receive_waiting(std::span<io::waiting_datagram<endpoint_type>> into) noexcept {
    return uring::detail::take_waiting(socket_.fd(), into);
  }
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept;
  // io::whole_datagram_socket's, for the families that it has.
  bool never_fragment() noexcept { return uring::never_fragment(socket_.fd()); }
  void close() noexcept { socket_.close(); }
  [[nodiscard]] int fd() const noexcept { return socket_.fd(); }

private:
  [[no_unique_address]] uring::fd_handle socket_;
  bool ipv6_; // its family, which stays
};
static_assert(io::whole_datagram_socket<system_socket>);

namespace detail {
// system_network::connect; `ipv6` as system_listener's.
task<io::outcome<system_stream>> connect(uring::ring& on, bool ipv6, io::ipv6_endpoint to,
                                         io::cancel_token stop);
} // namespace detail

static_assert(io::converted_stream<system_stream>);
static_assert(io::owned_write_stream<system_stream>);
static_assert(io::gather_write_stream<system_stream>);
static_assert(io::abortable_stream<system_stream>);
static_assert(io::stream_listener<system_listener>);
static_assert(io::datagram_socket<system_socket>);
static_assert(io::waiting_datagram_socket<system_socket>);
static_assert(io::together_datagram_socket<system_socket>);

} // namespace vtr::net
