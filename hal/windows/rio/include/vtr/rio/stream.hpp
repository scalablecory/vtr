// A Windows TCP connection over Registered I/O, under decision 0054's stream contract
// (vtr/io/stream.hpp). It is made from a connected iocp::tcp_stream whose socket was opened
// for it: tcp_options::registered_io, given to iocp::connect or to the listener.
//
// Reading: a stream keeps a small slot of registered memory (stream_options::slot_bytes) and
// waits for data there, so an idle connection holds no buffer. What arrives in the slot is
// copied into one of the engine's buffers, the reader's lease. Data that fills the slot is
// more than it holds: the next read gives Windows a whole buffer, which becomes the lease as
// it is, and so do the reads after it. The stream waits in its slot again after a receive
// that a slot would have held, and after a write that follows a receive which did not fill
// its buffer (an answer to all that came). Without a slot every read takes a buffer. Windows
// cannot take a receive back: one whose read was canceled stays, and what it brings waits
// for the next read; so a peer that sends much, gets no answer and falls silent leaves the
// waiting read with one buffer until it sends again or the stream closes.
//
// Writing: bytes that lie in one of the engine's buffers (buffers()) are sent from there;
// any others are copied into buffers first, as many pieces under way as
// stream_options::sends. A write that finds no buffer ends with no_buffer_space when
// nothing of the stream is under way that would bring one back.
// A completed write means that Windows is done with the bytes, not that the peer has them:
// a reset still loses them.
// Sends are handed to Windows in batches, once a pass of the port's loop and always before
// the port sleeps: writes issued together pay one call for all that `sends` lets go at once.
// A write with io::flush hands over its stream's before the call returns, as far as `sends`
// lets them go.
//
// Canceling a write that has started: Windows cannot take a send back either. When all of
// it was copied and handed over, it goes out whole and the write succeeds. When part of it
// was, the write ends canceled and the writes after it connection_aborted; reads go on. A
// write sent from the engine's buffers has to give those bytes up, so the connection is
// reset, and reads end with connection_aborted too. A canceled write behind another one ends
// in its turn if some of it is under way.
//
// close() (the engine's header says why): with every write complete it sends the end of the
// stream and keeps the Windows socket until the peer's end arrives, for engine_options::
// close_wait at most. With writes pending it resets the connection, the only way to end them;
// so does abort(). With received bytes unread it closes the socket at once, which resets the
// connection, as TCP does for every socket.
//
// Values and throws are stream.hpp's; no_buffer_space is a value of a read and of a write.
#pragma once

#include <cstdint>
#include <span>
#include <utility>
#include <vtr/io/stream.hpp>
#include <vtr/io/stream_ops.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/rio/engine.hpp>

namespace vtr::rio {

// The most pieces of writes that a stream may have under way.
inline constexpr std::uint32_t max_sends = 4;

// How a stream uses its engine.
struct stream_options {
  // Pieces of writes under way at once, 1 to max_sends. The stream takes as many
  // places in the engine's completion queue, and one more for its receive.
  std::uint32_t sends = 2;
  // The registered bytes in which the stream waits for data (the header comment), rounded
  // up to buffer_pool::alignment. 0 for none, and so is one as large as a buffer: a waiting
  // read then holds a buffer.
  std::uint32_t slot_bytes = 1024;
};

namespace detail {
struct stream_state;

// The operation policies (vtr/io/stream_ops.hpp), bodies in stream.cpp.
struct stream_read_ops {
  using stream_type = stream_state;
  // Panics when another read is outstanding.
  static void issue(stream_state& state, io::lease_read& op) noexcept;
  static void cancel(stream_state& state, io::lease_read& op) noexcept;
};
struct stream_write_ops {
  using stream_type = stream_state;
  static void issue(stream_state& state, io::lent_write& op) noexcept;
  static void cancel(stream_state& state, io::lent_write& op) noexcept;
};

// A state for the connected `socket`, which it does not own yet. Value: no_buffer_space.
// Throws: as basic_tcp_stream::adopt.
io::outcome<stream_state*> open_stream(engine& on, iocp::native_socket socket,
                                       const stream_options& options);
void own_socket(stream_state& state, iocp::socket_handle socket) noexcept;
void close_stream(stream_state* state, bool reset) noexcept;
void release_stream(stream_state* state) noexcept;
vtr::buffer_pool& stream_buffers(stream_state& state) noexcept;
iocp::native_socket stream_socket(const stream_state* state) noexcept;
} // namespace detail

// A connected TCP stream: io::stream and io::abortable (the header comment). Movable: a
// handle to the state its operations use. Its engine must outlive it.
template <io::endpoint E>
class basic_tcp_stream {
public:
  using endpoint_type = E;
  using read_awaiter = io::read_awaiter<detail::stream_read_ops>;
  using write_awaiter = io::write_awaiter<detail::stream_write_ops>;

  basic_tcp_stream() noexcept = default;
  // Takes the connection of `from`, which must have no operation in flight, and leaves
  // `from` closed; unless it fails, when `from` keeps it. Value: no_buffer_space at the
  // engine's limit of connections, or when Windows has no memory for the queues.
  // Throws: state_conflict (closed) for a closed stream; invalid_argument for a socket not
  // opened for Registered I/O, or for options out of range; std::bad_alloc; what Windows
  // reports for a connection that is gone (connection_failure, state_conflict).
  static io::outcome<basic_tcp_stream> adopt(engine& on, iocp::basic_tcp_stream<E>&& from,
                                             const stream_options& options = {}) {
    auto made = detail::open_stream(on, from.socket(), options);
    if (!made)
      return std::unexpected(made.error());
    detail::own_socket(**made, from.release());
    basic_tcp_stream stream;
    stream.state_ = *made;
    return stream;
  }
  basic_tcp_stream(basic_tcp_stream&& other) noexcept
      : state_(std::exchange(other.state_, nullptr)) {}
  basic_tcp_stream& operator=(basic_tcp_stream&& other) noexcept {
    if (this != &other) {
      detail::release_stream(state_);
      state_ = std::exchange(other.state_, nullptr);
    }
    return *this;
  }
  // Closes the stream.
  ~basic_tcp_stream() { detail::release_stream(state_); }

  // The operations panic on a stream that was moved from: there is nothing to issue on.
  read_awaiter read(io::cancel_token token = {}) { return {state(), token}; }
  write_awaiter write(std::span<const std::byte> bytes, io::write_mode mode = io::write,
                      io::cancel_token token = {}) {
    return {state(), bytes, mode, token};
  }
  // The engine's.
  vtr::buffer_pool& buffers() noexcept { return detail::stream_buffers(state()); }
  void close() noexcept { detail::close_stream(state_, false); }
  void abort() noexcept { detail::close_stream(state_, true); }
  // The socket, iocp::no_socket once closed; for its options and addresses.
  [[nodiscard]] iocp::native_socket socket() const noexcept {
    return detail::stream_socket(state_);
  }

private:
  detail::stream_state& state() const noexcept {
    VTR_ASSERT(state_ != nullptr);
    return *state_;
  }
  detail::stream_state* state_ = nullptr; // freed by the engine once Windows is done with it
};
using tcp_stream = basic_tcp_stream<io::ipv4_endpoint>;
using tcp6_stream = basic_tcp_stream<io::ipv6_endpoint>;

static_assert(io::stream<tcp_stream> && io::stream<tcp6_stream>);
static_assert(io::abortable<tcp_stream>);

} // namespace vtr::rio
