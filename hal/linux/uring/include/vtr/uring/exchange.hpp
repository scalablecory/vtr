// A kernel TCP socket under decision 0054's stream contract (vtr/io/stream.hpp), receiving
// through a provided-buffer ring (buffer_ring.hpp). Beside net.hpp's tcp_stream (the
// byte_stream), which is unchanged; a stream is made from a connected tcp_stream.
//
// Reading: a read with nothing queued submits one IORING_OP_RECV with IOSQE_BUFFER_SELECT
// (single-shot), so the kernel picks the buffer when data arrives and an idle connection
// holds none. The filled buffer becomes the reader's lease; dropping it puts it back into
// the buffer ring. A receive that completes after its read was canceled is queued for the
// next read (one buffer at most: the stream receives only for a read). A receive that
// finds the buffer ring empty is submitted again when the ring can take a buffer from its
// pool; else its read ends with no_buffer_space at once (decision 0124: nothing waits for
// a buffer), counted in no_buffer, and the data stays in the socket for the next read.
//
// Writing: the writer's bytes are sent from where they are, with no copy on our side, one
// IORING_OP_SEND at a time (MSG_WAITALL, MSG_NOSIGNAL) in the order the writes were issued: two
// sends in flight on one socket may be reordered by the kernel. A write completes when the kernel
// took all of its bytes into the socket. io::end shuts the output down (shutdown(2), synchronous)
// once its bytes were taken. io::more and io::write are submitted when the loop sleeps, or one pass
// later when it doesn't (ring::poll), with what else was queued; io::flush submits all of that
// before the call returns. A flush behind another write goes when that one was taken. Large writes
// use signed-length chunks; partial completions advance within the write. A zero-byte send
// completion fails the write and queued followers with io_failure.
//
// Operations that end outside a completion of their own (a queued write canceled,
// operations pending at close()) are ended from
// the completion of an IORING_OP_NOP the stream submits (a "kick"), so no coroutine is
// resumed inside the call that issued or canceled them.
//
// The state of a stream (the queue, the pending operations) is allocated with it and
// outlives the handle until its last operation in the kernel ended: closing or destroying
// a stream cancels its operations (cancellation is not reclamation). The buffer ring, and
// so the ring, must outlive every stream over it. Values and throws are stream.hpp's; a
// read or a write that cannot get an operation slot or an SQE ends with no_buffer_space,
// a value, nothing sent. Sources: io_uring_enter(2) (IOSQE_BUFFER_SELECT, IORING_OP_RECV,
// IORING_OP_SEND), the kernel's io_uring/net.c.
#pragma once

#include <cstdint>
#include <span>
#include <utility>
#include <vtr/io/stream.hpp>
#include <vtr/io/stream_ops.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/uring/buffer_ring.hpp>
#include <vtr/uring/net.hpp>

namespace vtr::uring {

// What one stream counted; only the stream writes them.
struct exchange_stats {
  std::uint64_t recvs = 0;     // receives submitted
  std::uint64_t sends = 0;     // sends submitted (a write cut short takes more than one)
  std::uint64_t no_buffer = 0; // reads ended no_buffer_space: the buffer ring empty
  std::uint64_t kicks = 0;     // NOPs submitted to end an operation from an event
};

namespace detail {
struct exchange_state;

// The operation policies (vtr/io/stream_ops.hpp), bodies in exchange.cpp.
struct exchange_read_ops {
  using stream_type = exchange_state;
  // Panics when another read is outstanding.
  static void issue(exchange_state& st, io::lease_read& op);
  static void cancel(exchange_state& st, io::lease_read& op) noexcept;
};
struct exchange_write_ops {
  using stream_type = exchange_state;
  static void issue(exchange_state& st, io::lent_write& op);
  static void cancel(exchange_state& st, io::lent_write& op) noexcept;
};

// A state over `buffers`, its socket set by the stream's constructor. Throws: std::bad_alloc.
exchange_state* open_exchange(buffer_ring& buffers);
// Closes the socket (with `reset`, abortively: SO_LINGER with a zero timeout) and ends the
// pending operations with closed, from their completions or a kick. Null or closed: nothing.
void close_exchange(exchange_state* st, bool reset) noexcept;
// The handle is gone: the state is freed once its last operation in the kernel ended.
void release_exchange(exchange_state* st) noexcept;
vtr::buffer_pool& exchange_buffers(exchange_state& st) noexcept;
exchange_stats exchange_counts(const exchange_state* st) noexcept;
int exchange_fd(const exchange_state* st) noexcept;
} // namespace detail

// A connected TCP stream under the stream contract: io::stream and io::abortable (the
// header comment). Movable: a handle to the state its operations use.
class tcp_exchange_stream {
public:
  using read_awaiter = io::read_awaiter<detail::exchange_read_ops>;
  using write_awaiter = io::write_awaiter<detail::exchange_write_ops>;

  tcp_exchange_stream() noexcept = default;
  // Takes the connected socket of `from` (which must have no operation in flight; it is
  // closed afterwards) and receives through `buffers`, which must outlive the stream and
  // its operations. Throws: std::bad_alloc for the state (`from` keeps its socket then);
  // state_conflict (closed) when `from` is closed.
  tcp_exchange_stream(tcp_stream&& from, buffer_ring& buffers);
  tcp_exchange_stream(tcp_exchange_stream&& other) noexcept
      : st_(std::exchange(other.st_, nullptr)) {}
  tcp_exchange_stream& operator=(tcp_exchange_stream&& other) noexcept {
    if (this != &other) {
      detail::release_exchange(st_);
      st_ = std::exchange(other.st_, nullptr);
    }
    return *this;
  }
  ~tcp_exchange_stream() { detail::release_exchange(st_); }

  // Panics on a moved-from stream: there is no state to issue on.
  read_awaiter read(io::cancel_token token = {}) { return {state(), token}; }
  write_awaiter write(std::span<const std::byte> bytes, io::write_mode mode = io::write,
                      io::cancel_token token = {}) {
    return {state(), bytes, mode, token};
  }
  // The pool the buffer ring's buffers came from.
  vtr::buffer_pool& buffers() noexcept { return detail::exchange_buffers(state()); }
  void close() noexcept { detail::close_exchange(st_, false); }
  // A reset (SO_LINGER with a zero timeout, then close): the peer reads what came before
  // it, then connection_reset.
  void abort() noexcept { detail::close_exchange(st_, true); }
  [[nodiscard]] exchange_stats stats() const noexcept { return detail::exchange_counts(st_); }
  // The socket; -1 once closed or moved from.
  [[nodiscard]] int fd() const noexcept { return detail::exchange_fd(st_); }

private:
  detail::exchange_state& state() const noexcept {
    VTR_ASSERT(st_ != nullptr);
    return *st_;
  }
  detail::exchange_state* st_ = nullptr; // freed after the handle and the last operation
};

static_assert(io::stream<tcp_exchange_stream>);
static_assert(io::abortable<tcp_exchange_stream>);

} // namespace vtr::uring
