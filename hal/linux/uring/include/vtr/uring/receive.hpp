// A connected TCP socket that receives by wait, look and consume (io::receive_stream, decision
// 0297), into buffers that the kernel picks from receive_buffers when data is there. Who waits for
// a first byte holds no buffer.
//
// A wait for a first byte begins one receive for many arrivals, which spares a submission for each
// request (IORING_RECV_MULTISHOT with a total, Linux 6.17). It goes on when the wait is over, so
// bytes may come that nobody asked for yet: less than two buffers' in all before it ends by
// itself, copied into pages, so that they hold no buffer. It is not begun while the kernel's ring
// is empty, nor on a stream whose `most_unread` is smaller than that; then, and on an older kernel
// or one that loses the end of such a receive (detail/flow_trial.hpp),
// a receive is in the kernel only while somebody waits.
//
// What a wait(beyond) leaves with the reader is at most `beyond` bytes and two buffers' more, and
// never more than the stream's `most_unread`; everything else stays in the kernel's socket buffer.
// Its memory follows the bytes, in whatever pieces they come: two buffers at most, or one block
// of pages with room for as much again as lies in it, or for 64 KiB where a fast sender fills
// what it is offered (twice that while the bytes move to a larger one). While the peer is silent a
// part of what a wait wants lies in a block of about its own size, and no buffer is held.
// The kernel moves the peer's window by what is received out of that buffer, so consume() opens
// nothing by itself here: it gives the buffer back, and the next wait that needs more makes the
// room. `full` says that `beyond` is `most_unread` or more.
//
// When the buffers are all with readers and the pool gives none (an allocator's limit), a wait
// that has something to receive stands in line, and each buffer that a reader gives back is the
// first one's. One that has nothing to receive yet waits for that alone, and hears an end or a
// reset without a buffer; one in the line hears it when it has its buffer. Without a limit the
// pool grows, and a system without memory ends the program (decision 0295).
//
// The writing side is the tcp_stream's (net.hpp). Single-threaded, as the ring. The ring outlives
// the stream and every lease of take(); the buffers outlive the open stream and the leases, but
// not the kernel's last operation on a closed one.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/io/receive_stream.hpp>
#include <vtr/uring/net.hpp>
#include <vtr/uring/receive_buffers.hpp>

namespace vtr::uring {

class receive_wait;

namespace detail {
struct receive_state; // src/receive.cpp
[[nodiscard]] receive_state* open_receive(int fd, receive_buffers& buffers,
                                          std::uint32_t most_unread);
void close_receive(receive_state* state) noexcept;
void release_receive(receive_state* state) noexcept;
std::span<const std::byte> received(const receive_state* state) noexcept;
void consume_received(receive_state* state, std::size_t count) noexcept;
vtr::lease take_received(receive_state* state, std::size_t count) noexcept;
void cancel_receive(io::cancel_registration* wait) noexcept;
} // namespace detail

// tcp_receive_stream's wait. At most one on a stream.
class receive_wait : io::cancel_registration {
public:
  receive_wait(detail::receive_state* from, std::size_t beyond, io::cancel_token stop) noexcept
      : from_(from), beyond_(beyond), stop_(stop) {}
  receive_wait(const receive_wait&) = delete;
  receive_wait& operator=(const receive_wait&) = delete;
  ~receive_wait(); // while it waits: what comes is the next wait's

  // Panics while another wait is out.
  [[nodiscard]] bool await_ready() noexcept;
  void await_suspend(std::coroutine_handle<> reader) noexcept;
  io::arrival await_resume() const;

private:
  friend struct detail::receive_state;
  friend void detail::cancel_receive(io::cancel_registration*) noexcept;

  detail::receive_state* from_; // alive while `waits_`
  std::size_t beyond_;
  io::cancel_token stop_;
  std::coroutine_handle<> reader_;
  io::arrival said_ = io::arrival::data;
  io::error failure_{}; // what await_resume throws
  bool waits_ = false;  // an operation in the kernel ends it
  bool canceled_ = false;
};

// The stream (the header comment) over `Socket`: tcp_stream, or net6.hpp's tcp6_stream.
template <class Socket>
class basic_receive_stream {
public:
  using endpoint_type = Socket::endpoint_type;
  // What lies unread in our buffers at most unless the constructor is told: a wait for a larger
  // message says `full`.
  static constexpr std::uint32_t default_most_unread = 1024 * 1024;

  basic_receive_stream() noexcept = default;
  // Takes the socket of `from`, which has no operation in flight and is closed afterwards.
  // Throws: state_conflict (closed) when `from` is closed; invalid_argument when `buffers` leaves
  // less than io::received_pieces::head_size free in front (buffer_ring_config::headroom), or
  // `most_unread` is 0 or more than io::received_pieces::largest. `from` keeps its socket then.
  basic_receive_stream(Socket&& from, receive_buffers& buffers,
                       std::uint32_t most_unread = default_most_unread)
      : state_(detail::open_receive(from.fd(), buffers, most_unread)) {
    socket_ = std::move(from);
  }
  basic_receive_stream(basic_receive_stream&& other) noexcept
      : socket_(std::move(other.socket_)), state_(std::exchange(other.state_, nullptr)) {}
  basic_receive_stream& operator=(basic_receive_stream&& other) noexcept {
    if (this != &other) {
      detail::release_receive(state_);
      socket_ = std::move(other.socket_);
      state_ = std::exchange(other.state_, nullptr);
    }
    return *this;
  }
  ~basic_receive_stream() { detail::release_receive(state_); }

  // io::receive_stream. Throws beside what that says: out_of_space (no_buffer_space) when the
  // kernel takes no operation now; nothing is lost then.
  [[nodiscard]] receive_wait wait(std::size_t beyond = 0, io::cancel_token stop = {}) noexcept {
    return {state_, beyond, stop};
  }
  [[nodiscard]] std::span<const std::byte> data() const noexcept {
    return detail::received(state_);
  }
  void consume(std::size_t count) noexcept { detail::consume_received(state_, count); }
  // The lease holds its whole buffer, also for one byte.
  [[nodiscard]] vtr::lease take(std::size_t count) noexcept {
    return detail::take_received(state_, count);
  }

  // tcp_stream's.
  auto write(vtr::lease bytes, io::cancel_token stop = {},
             io::write_mode mode = io::write) noexcept {
    return socket_.write(std::move(bytes), stop, mode);
  }
  auto write_owned(vtr::lease bytes, io::cancel_token stop = {},
                   io::write_mode mode = io::write) noexcept {
    return socket_.write_owned(std::move(bytes), stop, mode);
  }
  auto write_gather(vtr::lease ranges, io::cancel_token stop = {},
                    io::write_mode mode = io::write) noexcept {
    return socket_.write_gather(std::move(ranges), stop, mode);
  }
  void set_zero_copy(bool on) noexcept { socket_.set_zero_copy(on); }
  void shutdown_write() { socket_.shutdown_write(); }
  // A wait ends with closed, from the ring and not from inside the call.
  void close() noexcept {
    detail::close_receive(state_);
    socket_.close();
  }
  void abort() noexcept {
    detail::close_receive(state_);
    socket_.abort();
  }
  [[nodiscard]] int fd() const noexcept { return socket_.fd(); }
  [[nodiscard]] endpoint_type peer_endpoint() const noexcept { return socket_.peer_endpoint(); }

private:
  Socket socket_;
  // Freed after the handle and the kernel's last operation.
  detail::receive_state* state_ = nullptr;
};
class tcp6_stream;
using tcp_receive_stream = basic_receive_stream<tcp_stream>;
using tcp6_receive_stream = basic_receive_stream<tcp6_stream>;
static_assert(io::receive_stream<tcp_receive_stream>);

} // namespace vtr::uring
