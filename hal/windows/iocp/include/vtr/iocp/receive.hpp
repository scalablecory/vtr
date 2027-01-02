// A connected TCP socket that receives by wait, look and consume (io::receive_stream, decision
// 0297). Who waits for a first byte holds no buffer: Windows has a receive of zero bytes then,
// which ends when something is there, and the bytes are taken by a second call, which doesn't
// wait. So no buffer of ours is ever in Windows' hands, and nothing is received ahead.
//
// What a wait(beyond) leaves with the reader is at most `beyond` bytes and one receive more, and
// never more than the stream's `most_unread`; everything else stays in the socket's buffer. Its
// memory is one buffer of the pool, or one block of pages with room for as much again as lies in
// it, or for 64 KiB where a fast sender fills what it is offered. While the peer is silent a part
// of what a wait wants lies in a block of about its own size, and no buffer of the pool is held.
// Windows moves the peer's window by what is received out of the socket's buffer, so consume()
// opens nothing by itself here: the next wait that needs more makes the room. `full` says that
// `beyond` is `most_unread` or more.
//
// When the pool has reached its allocator's limit, a wait that has something to receive stands in
// line, and each buffer that comes back to the pool, by whomever, is the first one's. A wait
// that has nothing to receive hears an end or a reset without a buffer; one in the line hears it
// when it has its buffer. Without a limit the pool grows, and a system without memory ends the
// program (decision 0295).
//
// The writing side is the tcp_stream's (net.hpp). Single-threaded, as the port. The port and the
// pool outlive the stream, the pool and the page source every lease of take() too.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/core/intrusive.hpp>
#include <vtr/io/receive_wait.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::iocp {

namespace detail {
struct receive_state;
// A stream's place in the line.
struct line_place : list_hook {};
} // namespace detail

// Where the streams of one port receive, and the line of those that found no buffer there.
// `pool`'s buffers hold more than io::received_pieces::head_size bytes, which each piece keeps
// in front. Destroyed while a stream over it is open: a panic.
class receive_buffers : packet_source {
public:
  receive_buffers(port& on, vtr::buffer_pool& pool) noexcept
      : packet_source{.pass = &lend}, on_(&on), pool_(&pool) {}
  receive_buffers(const receive_buffers&) = delete;
  receive_buffers& operator=(const receive_buffers&) = delete;
  ~receive_buffers();

  [[nodiscard]] port& owner() const noexcept { return *on_; }
  [[nodiscard]] vtr::buffer_pool& pool() const noexcept { return *pool_; }
  [[nodiscard]] bool has_line() const noexcept { return !line_.empty(); }

private:
  friend struct detail::receive_state;
  // The port calls it while there is a line: it looks at the pool.
  static bool lend(packet_source& source, bool blocking) noexcept;

  port* on_;
  vtr::buffer_pool* pool_;
  intrusive_list<detail::line_place> line_;
  std::size_t open_ = 0; // streams that are not closed
};

namespace detail {
// Throws: as tcp_receive_stream's constructor. `socket` is where the handle is now.
receive_state* open_receive(socket_handle& socket, receive_buffers& buffers,
                            std::uint32_t most_unread);
void move_receive(receive_state* state, socket_handle& now) noexcept;
void close_receive(receive_state* state) noexcept;
void release_receive(receive_state* state) noexcept;
io::receiving* receiving_of(receive_state* state) noexcept;
} // namespace detail

// The stream (the header comment) over endpoint `E`.
template <io::endpoint E>
class basic_tcp_receive_stream {
  using socket_type = basic_tcp_stream<E>;

public:
  using endpoint_type = E;
  // What lies unread in our buffers at most unless the constructor is told: a wait for a larger
  // message says `full`.
  static constexpr std::uint32_t default_most_unread = 1024 * 1024;

  basic_tcp_receive_stream() noexcept = default;
  // Takes the socket of `from`, which has no operation in flight and is closed afterwards.
  // Throws: state_conflict (closed) when `from` is closed; invalid_argument when a buffer has no
  // room behind a piece's head, or `most_unread` is 0 or more than io::received_pieces::largest;
  // io_failure when Windows refuses. `from` keeps its socket then.
  basic_tcp_receive_stream(socket_type&& from, receive_buffers& buffers,
                           std::uint32_t most_unread = default_most_unread)
      : state_(detail::open_receive(from.handle(), buffers, most_unread)) {
    socket_ = std::move(from);
    detail::move_receive(state_, socket_.handle());
  }
  basic_tcp_receive_stream(basic_tcp_receive_stream&& other) noexcept
      : socket_(std::move(other.socket_)), state_(std::exchange(other.state_, nullptr)) {
    detail::move_receive(state_, socket_.handle());
  }
  basic_tcp_receive_stream& operator=(basic_tcp_receive_stream&& other) noexcept {
    if (this != &other) {
      close();
      detail::release_receive(state_);
      socket_ = std::move(other.socket_);
      state_ = std::exchange(other.state_, nullptr);
      detail::move_receive(state_, socket_.handle());
    }
    return *this;
  }
  ~basic_tcp_receive_stream() {
    close();
    detail::release_receive(state_);
  }

  // io::receive_stream. Throws beside what that says: out_of_space (no_buffer_space) when there
  // is no memory for an operation now; nothing is lost then.
  [[nodiscard]] io::receive_wait wait(std::size_t beyond = 0, io::cancel_token stop = {}) noexcept {
    return {detail::receiving_of(state_), beyond, stop};
  }
  [[nodiscard]] std::span<const std::byte> data() const noexcept {
    const io::receiving* const from = detail::receiving_of(state_);
    return from == nullptr ? std::span<const std::byte>{} : from->pieces.first();
  }
  void consume(std::size_t count) noexcept {
    VTR_ASSERT(state_ != nullptr);
    detail::receiving_of(state_)->pieces.consume(count);
  }
  // The lease holds its whole buffer, also for one byte.
  [[nodiscard]] vtr::lease take(std::size_t count) noexcept {
    VTR_ASSERT(state_ != nullptr);
    return detail::receiving_of(state_)->pieces.take(count);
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
  void shutdown_write() { socket_.shutdown_write(); }
  // A wait ends with closed, from the port and not from inside the call.
  void close() noexcept {
    detail::close_receive(state_);
    socket_.close();
  }
  void abort() noexcept {
    detail::close_receive(state_);
    socket_.abort();
  }
  [[nodiscard]] native_socket socket() const noexcept { return socket_.socket(); }
  [[nodiscard]] endpoint_type peer_endpoint() const noexcept { return socket_.peer_endpoint(); }
  [[nodiscard]] endpoint_type local_endpoint() const noexcept { return socket_.local_endpoint(); }

private:
  socket_type socket_;
  // Freed after the handle and Windows' last operation.
  detail::receive_state* state_ = nullptr;
};
using tcp_receive_stream = basic_tcp_receive_stream<io::ipv4_endpoint>;
using tcp6_receive_stream = basic_tcp_receive_stream<io::ipv6_endpoint>;
static_assert(io::receive_stream<tcp_receive_stream>);

} // namespace vtr::iocp
