// The stream contract of decision 0054 (proposed): the stream owns its operations, gives
// the reader the buffers it received, and borrows the writer's bytes. It stands beside
// concepts.hpp's `byte_stream`, which keeps working; `stream_adapters.hpp` converts
// either into the other. `reader.hpp` is a contiguous window over it for parsers. An
// implementation builds its operations from `stream_ops.hpp`.
//
// Reading:
// - read(token) completes with the next received bytes, as the active region of a lease
//   that becomes the caller's; an empty lease is the end of the stream. The stream chooses
//   the buffer and its size. Dropping the lease returns the buffer to its source.
// - A read waits while nothing is queued. Canceling it is local: the read completes
//   `canceled` and nothing received is lost; it stays queued for the next read.
// - One read at a time: a read issued while another is outstanding panics.
// - The receive queue is the flow control: a reader that stops reading stops the stream
//   receiving, once the queue is full.
//
// Writing:
// - write(bytes, mode, token) sends all of `bytes` or fails. The bytes stay the
//   caller's: they must stay valid and unchanged until the write completes, and the
//   stream touches none of them after it completes. Completion means reusable, not
//   delivered.
// - A write is issued when write() is called, and takes its place in the stream's order
//   then. Any number may be outstanding, from one coroutine or several; they are sent, and
//   they complete, in the order issued. Each pending write is its own awaiter, linked into
//   a list on the stream: the stream stores nothing per write.
// - The mode is each write's own and means what concepts.hpp says above `byte_stream`: with
//   io::more the stream may hold the bytes (a copy: the write completes all the same), with
//   io::write it passes them on, with io::flush they go to the wire now, and io::end beside
//   a level ends the output after them (an empty write with it is a shutdown alone).
// - Cancellation is a request. A write not yet started completes `canceled` with nothing
//   sent, and one whose token was requested before the call always does, whatever its mode: one
//   without bytes neither flushes nor ends the output. One in progress completes when the
//   stream has let go of its bytes, sent whole (a success) or failed with the output not
//   resumable (the writes after it fail too).
//
// Every operation:
// - An issued operation is awaited until it completes. Destroying its awaiter while it is
//   outstanding (the awaiting coroutine destroyed, or the awaiter dropped unawaited)
//   panics; so does destroying a coroutine whose operation completed but has not resumed
//   it yet. Stopping early is cancel, then await. An operation that already completed may
//   be dropped unawaited.
// - close() ends every outstanding operation with state_conflict (closed), each still to be
//   awaited, and releases the queued buffers. Shutdown code cancels or closes, then awaits:
//   it does not destroy tasks with operations outstanding.
// - A coroutine other than the caller is never resumed from inside the call that issued an
//   operation, or from inside request_cancel(). An operation may complete before it is
//   awaited (its await_ready is then true).
//
// What throws and what stays a value (decision 0096): `canceled` is a value of both
// operations, and `no_buffer_space` of a read whose stream could not take a buffer (an
// adapter over a byte_stream whose source was empty); the end of the stream is an empty
// lease. Thrown from await_resume: connection_failure (connection_reset) after the peer
// reset the stream, or for a write the peer can no longer receive; connection_failure
// (connection_aborted) for a write behind one canceled in progress; state_conflict
// (closed) for an operation pending at close() or issued after it, and a write issued
// after a shutdown write; what the device or kernel reports (io_failure).
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>

namespace vtr::io {

// Anything that hands out leases of one size (decision 0053 item 1): a buffer pool, a
// backend's registered region. try_acquire(headroom) returns an empty lease when the
// source is exhausted.
template <class P>
concept buffer_source = requires(P& p, std::uint32_t headroom) {
  { p.try_acquire(headroom) } -> std::same_as<vtr::lease>;
  { p.buffer_size() } -> std::convertible_to<std::uint32_t>;
};

// A reliable, ordered byte stream under decision 0054's contract (the header comment).
//  read(token): the next received bytes as a lease (empty: the end of the stream).
//  write(bytes, mode, token): sends `bytes`, lent until the write completes.
//  buffers(): a reference to the source of memory the stream sends best (and receives
//    into); bytes from anywhere else are accepted at the backend's cost for foreign memory.
//  close(): ends the stream and its outstanding operations (state_conflict (closed)).
template <class S>
concept stream = requires(S& s, std::span<const std::byte> bytes, write_mode mode, cancel_token t) {
  { s.read(t) } -> awaiter_of<outcome<vtr::lease>>;
  { s.write(bytes, mode, t) } -> awaiter_of<outcome<void>>;
  { s.buffers() } -> buffer_source;
  { s.close() } -> std::same_as<void>;
};

// A stream that can end abortively: the peer's reads fail with connection_reset once
// they reach the point of the abort, never end of stream (as concepts.hpp's
// abortable_stream). Releases the stream as close() does.
template <class S>
concept abortable = stream<S> && requires(S& s) {
  { s.abort() } noexcept -> std::same_as<void>;
};

} // namespace vtr::io
