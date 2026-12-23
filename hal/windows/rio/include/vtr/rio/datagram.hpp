// UDP sockets over Registered I/O: io::datagram_socket, and sends that Windows cuts into
// datagrams.
//
// Receiving: the socket keeps `receives` receives posted. Windows has no other room: a
// datagram that arrives while none is posted is dropped, whatever the socket's receive
// buffer is set to, and Windows does not count it. So `receives` is the socket's receive
// buffer, in datagrams: it must cover what arrives between two turns of the port's loop
// and whatever the consumer leaves waiting. stats().dry counts the times that every one was
// used up, when datagrams may have been lost.
// receive_from copies the datagram into the caller's lease, and the receive is posted again
// at the loop's next pass, before the port sleeps. The leases that a consumer keeps
// therefore take nothing from the depth.
//
// Sending: send_to copies the bytes into one of the socket's `sends` buffers, and ends with
// no_buffer_space at once when all are under way. send_segments gives Windows many
// datagrams of one size in one request (UDP segmentation offload), which costs about as
// much as a single one.
//
// Requests are handed to Windows in batches: each is queued with RIO_MSG_DEFER, and the
// loop's next pass commits them all, always before the port sleeps. A program that sends
// from several coroutines, or receives several datagrams in a turn, pays one call for them.
//
// Memory: every buffer is the socket's own, allocated and registered when it is made:
// locked_bytes() of it stay in RAM. Closing the socket cancels its requests; the memory goes
// back when Windows has ended them.
#pragma once

#include <coroutine>
#include <cstdint>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/rio/engine.hpp>

namespace vtr::rio {

// What a UDP socket may use; no field has a default, and 0 is refused.
struct datagram_limits {
  std::uint32_t receives;     // receives kept posted (the header comment)
  std::uint32_t receive_size; // the largest datagram; a longer one arrives cut short
  std::uint32_t sends;        // sends under way at once
  std::uint32_t send_size;    // the most bytes of one, all its segments together
};

// Counters a UDP socket keeps; only the socket writes them.
struct datagram_stats {
  std::uint64_t received = 0; // datagrams that arrived, the ones cut short included
  std::uint64_t sent = 0;     // sends that ended well (one of many segments counts once)
  std::uint64_t dry = 0;      // times that no receive was left posted
};

namespace detail {
struct datagram_state;

// An operation on a UDP socket, linked to it while it waits.
class datagram_op : public list_hook {
public:
  datagram_op(datagram_state* on, vtr::lease buffer, io::cancel_token token) noexcept
      : state(on), buffer(std::move(buffer)), token(token) {
    cancel.op = this;
  }
  datagram_op(const datagram_op&) = delete;
  datagram_op& operator=(const datagram_op&) = delete;
  // An operation may be dropped at any time: its buffers are the socket's.
  ~datagram_op();

  struct registration : io::cancel_registration {
    datagram_op* op = nullptr;
  };
  datagram_state* state; // null on a socket that was never bound
  vtr::lease buffer;     // the caller's
  io::cancel_token token;
  registration cancel;
  std::coroutine_handle<> waiter{};
  std::uint32_t send_slot = 0;  // a send's buffer, plus one; 0 for none
  bool canceled = false;        // its cancel was asked for
  bool truncated = false;       // a receive's datagram was longer than the room for it
  std::uint32_t size = 0;       // bytes received or sent
  io::error code{};             // how it ended
  iocp::socket_address source;  // a receive's
  iocp::socket_address arrived; // the address a received datagram was sent to
};

// Starts the operation. True when it ended already, else its waiter is resumed from the
// loop.
bool start_receive(datagram_op& op) noexcept;
bool start_send(datagram_op& op, const iocp::socket_address& to, std::uint32_t segment) noexcept;

datagram_state* open_datagram(engine& on, iocp::native_socket socket,
                              const datagram_limits& limits);
void close_datagram(datagram_state* state) noexcept;
void release_datagram(datagram_state* state) noexcept;
datagram_stats datagram_counts(const datagram_state* state) noexcept;
std::size_t datagram_bytes(const datagram_state* state) noexcept;
} // namespace detail

// The awaiter of a receive from `E`'s socket.
template <io::endpoint E>
class receive_awaiter {
public:
  receive_awaiter(detail::datagram_state* on, vtr::lease buffer, io::cancel_token token) noexcept
      : op_(on, std::move(buffer), token) {}
  bool await_ready() noexcept { return detail::start_receive(op_); }
  void await_suspend(std::coroutine_handle<> awaiting) noexcept { op_.waiter = awaiting; }
  // Throws: as basic_udp_socket::receive_from.
  io::completion<io::datagram_info<E>> await_resume() {
    io::completion<io::datagram_info<E>> done{std::unexpected(op_.code), std::move(op_.buffer)};
    if (op_.code == io::error{}) {
      io::datagram_info<E> info;
      info.size = op_.size;
      info.truncated = op_.truncated;
      info.source = iocp::from_native<E>(op_.source.bytes);
      info.destination = iocp::from_native<E>(op_.arrived.bytes).address();
      done.status = info;
    }
    return io::raise_failures(std::move(done), &io::is_datagram_outcome);
  }

private:
  detail::datagram_op op_;
};

// The awaiter of a send.
class send_awaiter {
public:
  send_awaiter(detail::datagram_state* on, vtr::lease buffer, const iocp::socket_address& to,
               std::uint32_t segment, io::cancel_token token) noexcept
      : op_(on, std::move(buffer), token), to_(to), segment_(segment) {}
  bool await_ready() noexcept { return detail::start_send(op_, to_, segment_); }
  void await_suspend(std::coroutine_handle<> awaiting) noexcept { op_.waiter = awaiting; }
  // Throws: as basic_udp_socket::send_to.
  io::completion<std::size_t> await_resume() {
    io::completion<std::size_t> done{std::unexpected(op_.code), std::move(op_.buffer)};
    if (op_.code == io::error{})
      done.status = op_.size;
    return io::raise_failures(std::move(done), &io::is_datagram_outcome);
  }

private:
  detail::datagram_op op_;
  iocp::socket_address to_;
  std::uint32_t segment_; // 0 for one datagram
};

// A bound UDP socket (the header comment). Its engine must outlive it.
template <io::endpoint E>
class basic_udp_socket {
public:
  using endpoint_type = E;
  using options_type = typename iocp::basic_udp_socket<E>::options_type;

  basic_udp_socket() noexcept = default;
  // Binds as iocp::basic_udp_socket::bind does, and posts the receives.
  // Throws: what that throws; invalid_argument for a limit of 0; out_of_space
  // (no_buffer_space) at the engine's limit of registered memory, or when Windows refuses
  // the memory or the queues; std::bad_alloc.
  static basic_udp_socket bind(engine& on, const E& at, const datagram_limits& limits,
                               options_type options = {}) {
    basic_udp_socket udp;
    options.registered_io = true;
    udp.socket_ = iocp::basic_udp_socket<E>::bind(on.owner(), at, options);
    udp.state_ = detail::open_datagram(on, udp.socket_.socket(), limits);
    return udp;
  }
  basic_udp_socket(basic_udp_socket&& other) noexcept
      : socket_(std::move(other.socket_)), state_(std::exchange(other.state_, nullptr)) {}
  basic_udp_socket& operator=(basic_udp_socket&& other) noexcept {
    if (this != &other) {
      release();
      socket_ = std::move(other.socket_);
      state_ = std::exchange(other.state_, nullptr);
    }
    return *this;
  }
  ~basic_udp_socket() { release(); }

  // The next datagram, copied into the lease's spare room. Any number may wait; they are
  // served in order. Values: io::is_datagram_outcome's; connection_refused is a port
  // unreachable that an earlier send met (udp_options::report_unreachable).
  // Throws: state_conflict (closed), pending at close() or after it; io_failure.
  receive_awaiter<E> receive_from(vtr::lease buffer, io::cancel_token token = {}) noexcept {
    return {state_, std::move(buffer), token};
  }
  // The lease's bytes as one datagram. Canceled once it has started, the send ends canceled
  // and the datagram still goes out; closed before the loop's next pass, the socket sends
  // nothing of it and the send throws closed. Values: io::is_datagram_outcome's.
  // Throws: invalid_argument (message_too_long) for more than datagram_limits::send_size
  // or than UDP carries; state_conflict (closed); io_failure.
  send_awaiter send_to(vtr::lease buffer, const E& to, io::cancel_token token = {}) noexcept {
    return {state_, std::move(buffer), iocp::to_native(to), 0, token};
  }
  // The lease's bytes as datagrams of `segment` bytes each, the last one shorter if they do
  // not divide: one request, and one completion with the bytes of all of them. Values and
  // throws: send_to's, and invalid_argument for a segment of 0.
  send_awaiter send_segments(vtr::lease buffer, const E& to, std::uint16_t segment,
                             io::cancel_token token = {}) noexcept {
    // 0 is send_to's; a size that no buffer has says what was asked.
    return {state_, std::move(buffer), iocp::to_native(to), segment != 0 ? segment : no_segment,
            token};
  }
  [[nodiscard]] endpoint_type local_endpoint() const noexcept { return socket_.local_endpoint(); }
  // As iocp::basic_udp_socket's.
  void set_ttl(std::uint8_t ttl) { socket_.set_ttl(ttl); }
  void close() noexcept {
    detail::close_datagram(state_);
    socket_.close();
  }
  [[nodiscard]] datagram_stats stats() const noexcept { return detail::datagram_counts(state_); }
  // The memory Windows keeps in RAM for this socket.
  [[nodiscard]] std::size_t locked_bytes() const noexcept { return detail::datagram_bytes(state_); }

  static constexpr std::uint32_t no_segment = ~std::uint32_t{0};

private:
  void release() noexcept {
    close();
    detail::release_datagram(std::exchange(state_, nullptr));
  }

  iocp::basic_udp_socket<E> socket_;
  detail::datagram_state* state_ = nullptr; // freed by the engine once Windows is done with it
};
using udp_socket = basic_udp_socket<io::ipv4_endpoint>;
using udp6_socket = basic_udp_socket<io::ipv6_endpoint>;

static_assert(io::datagram_socket<udp_socket> && io::datagram_socket<udp6_socket>);

} // namespace vtr::rio
