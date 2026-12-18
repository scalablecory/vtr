// Adapters between concepts.hpp's `byte_stream` and stream.hpp's `stream` (decision 0054),
// so code moves to the new contract one library at a time, and so each contract suite runs
// over an implementation of the other.
//
// byte_stream_as_stream<B, P>: a `stream` over a byte_stream B, whose reads take a buffer
//   from the source P (a byte_stream has none of its own). A read is one read of B into a
//   new buffer; a write lends its bytes to B's writes (as a borrowed lease, so B copies
//   them or sends them before its write completes), one write at a time in the order
//   issued, driven by a detached coroutine (a frame per run of writes, from the default
//   frame allocator). Canceling a read cancels B's read (B's rule: bytes it already took
//   come back with the read, so none are lost). A read that finds the source empty
//   completes with no_buffer_space, a value.
// stream_as_byte_stream<S>: a `byte_stream` over a stream S. A read copies from the lease
//   S returned into the caller's lease and keeps what does not fit for the next read; a
//   write lends the caller's lease to S and returns it when S's write completes (it is
//   written whole); shutdown_write() issues S's empty shutdown write and leaves it to
//   complete on its own (a failure of it is the next operation's).
//
// Both keep the contract they present: abandoning an operation of the stream adapter
// panics, and the byte-stream adapter panics where the inner stream would (an abandoned
// operation of S).
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstring>
#include <new>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream.hpp>
#include <vtr/io/stream_ops.hpp>

namespace vtr::io {

// A `stream` over the byte_stream B (the header comment). The source must outlive the
// adapter. Movable only while no operation is outstanding (a move then panics).
template <byte_stream B, buffer_source P>
class byte_stream_as_stream {
public:
  class read_awaiter;
  class write_awaiter;

  // `source` gives each read its buffer; it must outlive the adapter.
  byte_stream_as_stream(B inner, P& source) noexcept(std::is_nothrow_move_constructible_v<B>)
      : inner_(std::move(inner)), source_(&source) {}
  byte_stream_as_stream(byte_stream_as_stream&& other) noexcept(
      std::is_nothrow_move_constructible_v<B>)
      : inner_(std::move(other.inner_)), source_(other.source_), closed_(other.closed_) {
    VTR_ASSERT(other.idle());
  }
  byte_stream_as_stream& operator=(byte_stream_as_stream&&) = delete;
  ~byte_stream_as_stream() {
    if (!idle())
      vtr::panic("io::byte_stream_as_stream: destroyed with operations outstanding");
  }

  // Issues one read of B. Panics when another read is outstanding.
  read_awaiter read(cancel_token token = {}) { return {*this, token}; }
  // Issues the write: it takes its place in the order now. Throws: std::bad_alloc for the
  // frame of the coroutine that drives the writes.
  write_awaiter write(std::span<const std::byte> bytes, write_option option = write_option::none,
                      cancel_token token = {}) {
    return {*this, bytes, option, token};
  }
  P& buffers() noexcept { return *source_; }
  // Closes B; outstanding operations end as B ends them (state_conflict (closed)), and
  // writes queued behind them end with closed.
  void close() noexcept {
    closed_ = true;
    inner_.close();
  }
  void abort() noexcept
    requires abortable_stream<B>
  {
    closed_ = true;
    inner_.abort();
  }
  B& inner() noexcept { return inner_; }

private:
  bool idle() const noexcept { return !reading_ && writes_.empty() && !pumping_; }
  void issue(lent_write& op);
  static vtr::task<void> pump(byte_stream_as_stream* self);

  B inner_;
  P* source_;            // where reads take their buffers
  write_list writes_;    // the writes issued and not yet ended, in order
  bool reading_ = false; // a read is outstanding
  bool pumping_ = false; // the coroutine driving writes_ runs (or is suspended in B's write)
  bool closed_ = false;  // close() or abort() was called
  bool broken_ = false;  // a write was canceled partway: the output cannot go on
};

// A `byte_stream` over the stream S (the header comment). Movable while it has no shutdown
// write outstanding (a move then panics).
template <stream S>
class stream_as_byte_stream {
  using inner_read = decltype(std::declval<S&>().read(cancel_token{}));
  using inner_write = decltype(std::declval<S&>().write(std::span<const std::byte>{},
                                                        write_option::none, cancel_token{}));

public:
  class read_awaiter;
  class write_awaiter;

  explicit stream_as_byte_stream(S inner) noexcept(std::is_nothrow_move_constructible_v<S>)
      : inner_(std::move(inner)) {}
  stream_as_byte_stream(stream_as_byte_stream&& other) noexcept(
      std::is_nothrow_move_constructible_v<S>)
      : inner_(std::move(other.inner_)), leftover_(std::move(other.leftover_)),
        closed_(other.closed_), shut_(other.shut_) {
    VTR_ASSERT(!other.shutdown_issued_);
  }
  stream_as_byte_stream&
  operator=(stream_as_byte_stream&& other) noexcept(std::is_nothrow_move_assignable_v<S>) {
    if (this != &other) {
      close();
      VTR_ASSERT(!other.shutdown_issued_);
      inner_ = std::move(other.inner_);
      leftover_ = std::move(other.leftover_);
      closed_ = other.closed_;
      shut_ = other.shut_;
    }
    return *this;
  }
  ~stream_as_byte_stream() { close(); }

  read_awaiter read(vtr::lease buffer, cancel_token token = {}) {
    return {*this, std::move(buffer), token};
  }
  write_awaiter write(vtr::lease buffer, cancel_token token = {},
                      write_option option = write_option::none) {
    return {*this, std::move(buffer), token, option};
  }
  // Issues S's shutdown write; a second call does nothing. Throws: state_conflict (closed)
  // after close().
  void shutdown_write();
  void close() noexcept;
  void abort() noexcept
    requires abortable<S>
  {
    if (!closed_)
      inner_.abort();
    close();
  }
  S& inner() noexcept { return inner_; }

private:
  S inner_;
  vtr::lease leftover_; // received bytes the last read had no room for
  union {
    inner_write shutdown_; // S's shutdown write, while shutdown_issued_
  };
  bool shutdown_issued_ = false; // shutdown_ holds a write
  bool closed_ = false;          // close() or abort() was called
  bool shut_ = false;            // shutdown_write() was called
};

} // namespace vtr::io

#include <vtr/io/detail/stream_adapters_impl.hpp>
