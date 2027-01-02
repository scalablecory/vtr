// TLS over any converted io::byte_stream. tls::stream is itself a converted byte_stream, so
// a protocol written against the concept (http) runs over TLS unchanged: the composition
// runs the handshake, then hands the stream over.
//
//   tls::server<P, Signer> conn(cfg, storage);
//   tls::stream_state st(conn, std::move(tcp), {.in = in, .out = out, .plain = plain});
//   if (co_await st.handshake(stop))     // false: canceled; a failure throws
//     co_await http::serve_connection(io::legacy_stream(st.handle()), ...);
//   st.close();
//   co_await st.quiesce(); // before `st` and its buffers go
//
// The state (stream_state) owns the transport and refers to the TLS connection (a
// tls::client or tls::server, sans-I/O) and to three caller buffers:
//   in     received records, of a transport that only has read(lease) ("Receiving" below;
//          another needs none); at least max_record (5 + 2^14 + 256) bytes, the largest a
//          record can be. Application data is opened in place and copied out by read().
//   out    records waiting for the transport; at least min_out (and the largest flight
//          the connection sends: the server's first holds its certificate chain).
//   plain  plaintext written and not yet sealed: held while the transport is busy, so
//          small writes made meanwhile leave as one record (any size, 1 byte or more).
// stream objects are handles to it: moving one moves the handle, and the state stays put
// (its operations refer to it).
//
// Writing. A write copies into `plain` and returns; one sender (the pump, a task started
// when there is something to send and none is running) seals `plain` into records and
// writes them to the transport, so with the transport idle a write is sealed at once and
// writes made while it is busy leave as one record. The modes (decision 0293):
//   io::more   the bytes wait in `plain` for what follows, with no limit in time, until a
//              write without io::more (one of no bytes too), an end or shutdown_write(). A
//              full `plain` is sealed all the same.
//   io::write  the bytes go to the transport, with what waited, once it has taken what went
//              before.
//   io::flush  as io::write, and the write completes once the transport has taken
//              everything written so far, the last transport write carrying io::flush. The
//              transport gets one of no bytes when nothing is left here: it may hold some.
//   io::end    beside a level: the write completes once the transport has taken everything,
//              then close_notify (RFC 8446 6.1) in the same transport write as the last
//              record, which carries io::end (TCP: the FIN rides with it). Later writes
//              throw state_conflict (closed); reading goes on (TLS 1.3 half-close).
// io::flush and io::end apply when the whole region is accepted. The transport is told
// io::more with a record when all of it was given so, or when the pump has the next one to
// write, and always gets the write that such a promise asks for, of no bytes if need be.
// shutdown_write() does the same without data: the pump sends what is held, then
// close_notify, then the transport's shutdown. A write waits while `plain` is full.
// Canceling a write that waits for the transport cancels the transport write in flight:
// part of a record may have gone, so the stream's output ends (close it). One whose token was
// requested before it began takes nothing, and the output goes on.
//
// Receiving. Over a transport that gives the receive contract (vtr/io/receive_stream.hpp:
// `receives`) the stream gives it too: wait(), data(), consume() and take(), and read() is a wait
// and a copy. Records are taken from the transport inside a wait, one at a time, so what nobody
// asked for stays there and its window bounds it; what has come of one lies in
// received_records.hpp's block, not in the transport's buffers, and is shown once its tag was
// checked. A stream that waits for a record of which nothing came holds no buffer, and neither
// does one whose text was all consumed. `full` is said from most_unread on. What is below about
// room in `out` holds for a wait as for a read, with the transport's window in the place of `in`;
// a wait that was destroyed has lost nothing.
//
// Reading. read() returns application data from the records received, as much as the lease's spare
// room takes (the rest stays for the next read). 0 (EOF) means the peer's close_notify arrived. A
// KeyUpdate or alert the connection answers while reading goes out through the pump. A read
// canceled by its token returns canceled with its lease and the stream usable; destroying a read's
// awaiter while it waits on a read of the transport abandons that (the transport may still
// write into `in`, which then has to outlive the state: stream_buffers::owner), so later reads
// throw io_failure. A read may have to wait for room in `out` (the transport has not taken what the
// connection must send first, such as the answers to a peer's KeyUpdates while that peer does not
// read). It reads the transport meanwhile, and that read is what a cancellation ends: the output
// goes on. Only when there is nothing to read, since `in` is full, the transport's input has ended
// or failed, or an earlier read was abandoned, does a cancellation end the output, as a waiting
// write's does. What came before such an end is read first. So does that of a handshake that waits
// for room, and of a failed one that waits for its alert to go out, which then throws the failure.
//
// Errors (decision 0096; the README's "### Errors" has the guarantees). Values: a read's
// byte count, 0 at close_notify (item 4.2); a write's bytes accepted; `canceled` for an
// operation whose own token was canceled (4.5), which handshake() returns as false. All
// else throws from the operation's awaiter, after its lease went back to its pool:
// - A connection that failed with an alert, ours or the peer's: tls::raise_alert's kind
//   (authentication_failure for a refused certificate, signature or MAC; protocol_failure
//   for a broken protocol; connection_failure for internal_error), the alert as the
//   detail. Every error alert ends the connection (RFC 8446 6.2), so a peer causes at most
//   one per connection, as a TCP reset (decision 0096 R3), never one per record: it is not
//   line-rate input (item 4.3). The stream is then broken: every later read, write,
//   shutdown_write() and update_key() throws the same; our alert still goes out.
// - The transport's failures, caught at one boundary (detail::transport_op) and kept as
//   their code: thrown again as the kind async-io's raise_failure gives that code (the
//   transport's detail is not kept). A transport read that failed is not remembered: the
//   next read asks the transport again.
// - A truncation (the transport's EOF without close_notify, RFC 8446 6.1) and close_notify
//   during the handshake: connection_failure (connection_reset).
// - Misuse (decision 0096 R10): state_conflict (closed) on a closed stream and for a write
//   after the write side was shut down; state_conflict (not_connected) before the
//   handshake; invalid_argument for a read into a lease with no room and a second
//   handshake.
// - The output ended by another operation's cancellation (above): state_conflict
//   (canceled) for an operation that did not ask for it (item 16).
//
// close() closes the transport at once: operations in flight throw state_conflict
// (closed), and without a prior shutdown the peer sees the transport end without
// close_notify (which it detects as a truncation). What `plain` and `out` hold is dropped, so
// a graceful end is an awaited write with io::end first (of no bytes will do), under a token
// with a limit: a peer that doesn't read makes it wait. shutdown_write() doesn't wait, and a
// close() right behind it drops what it was to send. abort(), when the transport has one
// (io::abortable_stream), does the same through the transport's abort() (TCP: a reset):
// no close_notify and no alert are sent, what `plain` and `out` hold is dropped, and the
// peer's reads fail rather than end. The state must outlive every operation and the pump:
// await quiesce() after close() or abort() before destroying it (the destructor panics if
// the pump is still running).
//
// Frames: the state's coroutines (read, write, handshake, the pump) take their frames
// from `Frames` (decision 0040); the pump's starter frame from the default pool.
// One read and one write may be in flight at once, as on any byte_stream.
//
// The pump's hook (`Hook`, no_pump_hook by default, which costs no byte, call or branch):
// an observer that wants to know when written plaintext has gone to the transport (an
// event log ending a request when its response's last byte is on the wire) is told of two
// things: `sealed(n, queued)` after the pump seals `n` more bytes of `plain` into records,
// which end at byte `queued` of `out`, and `written(taken)` after each transport write the
// pump makes returns, having taken `taken` bytes from the front of `out`. Counting what
// was taken, the hook places each seal's last byte in the transport's byte stream: the
// written plaintext up to a seal's end is in the transport once the bytes taken reach
// that place (plaintext written and not yet sealed is held_plaintext()). A seal covers what
// `plain` held then, so a byte's place is the end of its seal's records, never before it.
// Other bytes queued in `out` (a KeyUpdate, an alert) count as taken bytes too. The hook
// is called on the pump's coroutine, between its transport writes; it must not throw,
// resume a coroutine or destroy the state.
#pragma once

#include <algorithm>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/frame.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/receive_stream.hpp>
#include <vtr/tls/alert.hpp>
#include <vtr/tls/connection.hpp>
#include <vtr/tls/record.hpp>
#include <vtr/tls_stream/detail/receive_op.hpp>
#include <vtr/tls_stream/input_owner.hpp>
#include <vtr/tls_stream/received_records.hpp>

namespace vtr::tls {

// What the adapter needs of a connection: tls::client and tls::server.
template <class C>
concept stream_connection = requires(C& c, std::span<std::byte> b, std::span<const std::byte> d) {
  { c.receive(b, b) } -> std::same_as<step>;
  { c.write(d, b) } -> std::same_as<result<write_step>>;
  { c.close(b) } -> std::same_as<result<std::size_t>>;
  { c.connected() } -> std::convertible_to<bool>;
};

// The caller's three buffers (the file comment gives their sizes), and who owns `in` while a read
// of the transport writes into it: without an owner `in` has to outlive each such read itself,
// an abandoned one too.
struct stream_buffers {
  std::span<std::byte> in;
  std::span<std::byte> out;
  std::span<std::byte> plain;
  input_owner* owner = nullptr;
};

// The pump's hook that observes nothing (the file comment, "The pump's hook").
struct no_pump_hook {};

// What a pump hook offers (the file comment): told of each seal and each transport write.
template <class H>
concept pump_hook = std::same_as<H, no_pump_hook> || requires(H& hook, std::size_t n) {
  { hook.sealed(n, n) } noexcept;
  { hook.written(n) } noexcept;
};

// What the stream waits on before a transport read (decision 0244 amendment A4): during the
// handshake the peer's flight; after it, the rest of a record of which `have` bytes came
// (`need` the whole record's, header included, once its header has; 0 before), or, with
// nothing of one, the next record.
struct read_wait {
  // What the read is for.
  enum class on : std::uint8_t { peer_flight, record_rest, next_record };
  on what;
  std::size_t have;
  std::size_t need;
};
// A pump hook that also follows the reads' waits: `reading(wait)` before each transport read
// the stream makes, on the reading coroutine; it must not throw, resume a coroutine or
// destroy the state. A hook without it is told nothing of them, at no cost.
template <class H>
concept read_wait_hook = requires(H& hook, const read_wait& wait) {
  { hook.reading(wait) } noexcept;
};

// A stream's buffers, and its connection's room for handshake messages in several records.
struct stream_rooms {
  stream_buffers buffers;
  std::span<std::byte> messages;
};
// A pump hook that has the stream's buffers in two sizes, for a stream that can rest
// (stream_state::rest(); resting_pages.hpp has one). `give_back()` takes the large ones away,
// wiped, and returns small ones: `in` of a record header at least, and `out` of min_out. `take()`
// returns large ones, as a stream's first ones are. Both have the owner of the first. The stream
// says how many bytes of `in` and `out` it has used, and whether any of `messages`, so that no more
// has to be wiped.
template <class H>
concept rooms_hook = pump_hook<H> && requires(H& hook, std::size_t size) {
  { hook.give_back() } noexcept -> std::same_as<stream_buffers>;
  { hook.take() } noexcept -> std::same_as<stream_rooms>;
  { hook.used_in(size) } noexcept;
  { hook.used_out(size) } noexcept;
  { hook.used_messages() } noexcept;
};

template <stream_connection Conn, io::converted_stream Inner, class Frames, pump_hook Hook>
class stream_state;

// (Beside those of detail/receive_op.hpp.)
namespace detail {

// An operation as an awaiter: a task awaited at once (the io concepts take awaiters with
// await_ready/await_resume, which vtr::task, awaited by co_await, does not have).
// Throws: what the task's body let escape.
template <class T>
class task_op {
public:
  explicit task_op(vtr::task<T> t) noexcept : t_(std::move(t)) {}
  bool await_ready() const noexcept { return false; }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) noexcept {
    auto h = t_.handle();
    h.promise().continuation = caller;
    return h;
  }
  T await_resume() {
    t_.handle().promise().rethrow_failure();
    return t_.handle().promise().take();
  }

private:
  vtr::task<T> t_;
};

// A stream_state operation as the byte_stream's awaiter: the operation (a task, which
// keeps every failure as a code) runs to completion, then await_resume raises what is
// not a value for it (the file comment's "Errors"; State::raise_failure picks the kind).
// `R` is io::completion<std::size_t> (read, write: the completion; on a throw `done` is
// destroyed while unwinding, so its lease is back in its pool before any handler runs) or
// io::outcome<void> (the handshake: true, or false when canceled).
template <class State, class R>
class raising_op {
public:
  raising_op(State& s, vtr::task<R> t, io::cancel_token token) noexcept
      : state_(&s), op_(std::move(t)), token_(token) {}
  bool await_ready() const noexcept { return false; }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) noexcept {
    return op_.await_suspend(caller);
  }
  // Throws: the file comment's "Errors".
  auto await_resume() {
    R done = op_.await_resume();
    if constexpr (std::same_as<R, io::outcome<void>>) {
      if (done)
        return true;
      check(done.error());
      return false;
    } else {
      if (!done.status)
        check(done.status.error());
      return done;
    }
  }

private:
  // Whether `code` is a value for this operation: canceled by its own token; every
  // other code, `canceled` included when someone else's cancellation ended the output, is
  // thrown (no operation here produces no_buffer_space).
  bool value(io::error code) const noexcept {
    return code == io::error::canceled && token_.requested();
  }
  void check(io::error code) const {
    if (!value(code))
      state_->raise_failure(code);
  }
  State* state_;
  task_op<R> op_;
  io::cancel_token token_;
};

// The conversion boundary of the transport (decision 0096 item 17, the README's
// "### Errors"): every transport read and write the state awaits goes through it. The
// transport throws its failures; this catches a `vtr::failure` and returns its code, with
// an empty lease (the transport released its lease, a borrowed view of `in` or `out`,
// while throwing), so the state keeps one failure form, the code, and raises it at the
// operation that sees it. Nothing but the code is recorded in the handler.
template <class A>
class transport_op {
public:
  // `make()` returns the transport's operation (a prvalue: awaiters are built in place).
  template <class Make>
  transport_op(std::in_place_t, Make make) : op_(make()) {}
  transport_op(const transport_op&) = delete;
  transport_op& operator=(const transport_op&) = delete;
  bool await_ready() noexcept { return op_.await_ready(); }
  decltype(auto) await_suspend(std::coroutine_handle<> waiter) noexcept {
    return op_.await_suspend(waiter);
  }
  // Throws: only what the transport throws that is not a `vtr::failure` (std::bad_alloc).
  io::completion<std::size_t> await_resume() {
    io::error code{};
    try {
      return op_.await_resume();
    } catch (const vtr::failure& f) {
      code = f.code();
    }
    return {std::unexpected(code), vtr::lease{}};
  }

private:
  A op_;
};

// One coroutine waiting in a slot until the pump wakes it. Destroying the awaiter (its
// coroutine destroyed while waiting) empties the slot, so no one resumes a dead frame.
struct slot_wait {
  std::coroutine_handle<>* slot;
  std::coroutine_handle<> me{};
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept {
    me = h;
    *slot = h;
  }
  void await_resume() noexcept { me = {}; }
  ~slot_wait() {
    if (me && *slot == me)
      *slot = {};
  }
};

inline void wake(std::coroutine_handle<>& slot) noexcept {
  if (auto h = std::exchange(slot, {}))
    h.resume();
}

} // namespace detail

// The byte_stream: a handle to a stream_state. Its operations are the state's (below).
template <stream_connection Conn, io::converted_stream Inner,
          class Frames = vtr::alloc::default_pool, pump_hook Hook = no_pump_hook>
class stream {
public:
  using state_type = stream_state<Conn, Inner, Frames, Hook>;
  using op_type = detail::raising_op<state_type, io::completion<std::size_t>>;
  stream() noexcept = default;
  // `state` must outlive the handle.
  explicit stream(state_type& state) noexcept : s_(&state) {}
  stream(stream&& other) noexcept : s_(std::exchange(other.s_, nullptr)) {}
  stream& operator=(stream&& other) noexcept {
    if (this != &other) {
      close();
      s_ = std::exchange(other.s_, nullptr);
    }
    return *this;
  }
  ~stream() { close(); }

  auto read(vtr::lease buffer, io::cancel_token token = {}) {
    return s_->read(std::move(buffer), token);
  }
  // The receive contract's (vtr/io/receive_stream.hpp), over a transport that gives it.
  auto wait(std::size_t beyond = 0, io::cancel_token stop = {}) noexcept
    requires io::receive_stream<Inner>
  {
    return s_->wait(beyond, stop);
  }
  [[nodiscard]] std::span<const std::byte> data() const noexcept
    requires io::receive_stream<Inner>
  {
    return s_->data();
  }
  void consume(std::size_t count) noexcept
    requires io::receive_stream<Inner>
  {
    s_->consume(count);
  }
  [[nodiscard]] vtr::lease take(std::size_t count) noexcept
    requires io::receive_stream<Inner>
  {
    return s_->take(count);
  }
  op_type write(vtr::lease buffer, io::cancel_token token = {}, io::write_mode mode = io::write) {
    return s_->write(std::move(buffer), token, mode);
  }
  // Throws: state_conflict (closed) on a handle that refers to no state; else as
  // stream_state::shutdown_write().
  void shutdown_write() {
    if (s_ == nullptr)
      vtr::raise<vtr::state_conflict>(vtr::errc::closed);
    s_->shutdown_write();
  }
  void close() noexcept {
    if (s_)
      s_->close();
  }
  void abort() noexcept
    requires io::abortable_stream<Inner>
  {
    if (s_)
      s_->abort();
  }
  // The state's, for whoever reads the stream and says when it is quiet.
  [[nodiscard]] bool can_rest() const noexcept
    requires rooms_hook<Hook>
  {
    return s_ != nullptr && s_->can_rest();
  }
  void rest() noexcept
    requires rooms_hook<Hook>
  {
    if (s_ != nullptr)
      s_->rest();
  }
  [[nodiscard]] state_type* state() const noexcept { return s_; }
  // The transport's remote end, for a transport that knows it (a TCP stream). The handle
  // must refer to a state.
  [[nodiscard]] auto peer_endpoint() const noexcept
    requires requires(const Inner& inner) { inner.peer_endpoint(); }
  {
    return std::as_const(s_->transport()).peer_endpoint();
  }

private:
  state_type* s_ = nullptr;
};

// The state of one TLS stream: the transport, the connection's records in flight and the
// pump (the file comment). Its bodies are in detail/stream_state.hpp. `Hook`: the pump's
// hook (the file comment).
template <stream_connection Conn, io::converted_stream Inner,
          class Frames = vtr::alloc::default_pool, pump_hook Hook = no_pump_hook>
class stream_state {
public:
  using op_type = detail::raising_op<stream_state, io::completion<std::size_t>>;
  using handshake_type = detail::raising_op<stream_state, io::outcome<void>>;

  // The smallest `out`: room for a record of plaintext's overhead, close_notify and what
  // a read may have to answer (a KeyUpdate, an alert), with `reserve` kept for the last.
  static constexpr std::size_t reserve = 128;
  static constexpr std::size_t min_out = reserve + 2 * (record_header_size + 1 + 16) + 64;

  // Whether the transport gives the receive contract, and so this stream does.
  static constexpr bool receives = io::receive_stream<Inner>;
  // wait(beyond) opens one more record while no more than `beyond` lie here, and says `full` from
  // this on: so a stream holds that much unread text and a record's at the most.
  static constexpr std::size_t most_unread = 64 * std::size_t{1024};

  // `connection`, `buffers` and `frames` must outlive the state.
  stream_state(Conn& connection, Inner inner, stream_buffers buffers,
               Frames& frames = vtr::default_frames) noexcept
      : conn_(&connection), inner_(std::move(inner)), in_(buffers.in), q_(buffers.out),
        plain_(buffers.plain), owner_(buffers.owner), frames_(frames) {
    VTR_ASSERT((receives && !rooms_hook<Hook>) || in_.size() >= max_record);
    VTR_ASSERT(q_.size() >= min_out);
    VTR_ASSERT(!plain_.empty());
  }
  stream_state(const stream_state&) = delete;
  stream_state& operator=(const stream_state&) = delete;
  ~stream_state() {
    // The pump refers to this state until its transport write completes: quiesce().
    VTR_ASSERT(!pump_running_);
  }

  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }

  // A handle; several may exist, but one read and one write at a time over all of them.
  [[nodiscard]] tls::stream<Conn, Inner, Frames, Hook> handle() noexcept {
    return tls::stream<Conn, Inner, Frames, Hook>(*this);
  }
  // The pump's hook (the file comment), for its observer to set up before the first write.
  [[nodiscard]] Hook& hook() noexcept
    requires(!std::same_as<Hook, no_pump_hook>)
  {
    return hook_;
  }
  // Plaintext written and not yet sealed into records (`plain`'s bytes held).
  [[nodiscard]] std::size_t held_plaintext() const noexcept { return plain_len_; }
  [[nodiscard]] Conn& connection() noexcept { return *conn_; }
  [[nodiscard]] Inner& transport() noexcept { return inner_; }
  // The alert that ended the connection (sent, or with peer_failed() received); nullopt
  // while it has not failed.
  [[nodiscard]] std::optional<alert> failure() const noexcept { return alert_; }
  [[nodiscard]] bool peer_failed() const noexcept { return alert_from_peer_; }
  [[nodiscard]] bool handshake_done() const noexcept { return handshake_done_; }

  // Runs the handshake (a client first sends its ClientHello); true once connected, false
  // when `token` canceled it. After a failure our alert, if there was one, has gone out
  // when the transport took it (failure() names it).
  // Throws: the alert's kind (raise_alert) when ours or the peer's ended the handshake;
  // connection_failure (connection_reset) when the transport ended or the peer's
  // close_notify did; invalid_argument when called a second time; what the transport
  // throws.
  handshake_type handshake(io::cancel_token token = {});

  // Completes when nothing is being sent (the pump has stopped).
  vtr::task<void> quiesce();

  // The byte_stream's read and write (the file comment).
  // Throws: the file comment's "Errors"; what the transport throws.
  auto read(vtr::lease buffer, io::cancel_token token = {}) {
    if constexpr (receives)
      return detail::copying_op<stream_state>(*this, std::move(buffer), token);
    else
      return op_type(*this, run_read(std::move(buffer), token), token);
  }
  // The receive_stream's operations (the file comment, "Receiving").
  // Throws: as read().
  auto wait(std::size_t beyond = 0, io::cancel_token stop = {}) noexcept
    requires io::receive_stream<Inner>
  {
    return detail::receive_op<stream_state>(*this, beyond, stop);
  }
  [[nodiscard]] std::span<const std::byte> data() const noexcept
    requires io::receive_stream<Inner>
  {
    return received_.text();
  }
  void consume(std::size_t count) noexcept
    requires io::receive_stream<Inner>
  {
    received_.consume(count);
  }
  [[nodiscard]] vtr::lease take(std::size_t count) noexcept
    requires io::receive_stream<Inner>
  {
    return received_.take(count);
  }
  // The bytes of the block that holds what has come, 0 without one.
  [[nodiscard]] std::size_t received_block() const noexcept
    requires io::receive_stream<Inner>
  {
    return received_.block_bytes();
  }
  op_type write(vtr::lease buffer, io::cancel_token token = {}, io::write_mode mode = io::write);

  // No more writes: the pump sends what is held, close_notify, then the transport's
  // shutdown. A second call does nothing.
  // Throws: state_conflict (closed) once closed, (not_connected) before the handshake;
  // the connection's failure (the file comment's "Errors") once it failed.
  void shutdown_write();

  void close() noexcept;
  // close() through the transport's abort(): no close_notify, nothing held is sent, the
  // peer's reads fail. A no-op on a closed stream.
  void abort() noexcept
    requires io::abortable_stream<Inner>;

  // Sends a KeyUpdate (RFC 8446 4.6.3), with update_requested when `ask_peer`, after the
  // records already sealed (plaintext still held is sealed under the new key). False when
  // `out` has no room for it now (exhaustion: retry once the pump has sent).
  // Throws: state_conflict (closed) once closed or the write side shut down,
  // (not_connected) before the handshake; the connection's failure once it failed;
  // invalid_argument when the connection refuses it.
  [[nodiscard]] bool update_key(bool ask_peer)
    requires requires(Conn& c, std::span<std::byte> o) { c.update_key(true, o); };

  // Whether the large buffers hold nothing and nobody needs them, but for a read that waits for the
  // peer's next record: nothing is on its way out, no record has begun, and neither side has ended.
  // To cancel the read that waits ends no output then.
  [[nodiscard]] bool can_rest() const noexcept
    requires rooms_hook<Hook>
  {
    if constexpr (receives)
      if (!received_.empty())
        return false;
    return handshake_done_ && !closed_ && !pump_running_ && !room_wait_ && in_len_ == 0 &&
           q_len_ == 0 && plain_len_ == 0 && !peer_closed_ && !in_ended_ && !in_failed_ &&
           !in_error_ && !out_error_ && !write_shut_ && !conn_->mid_message();
  }
  // Gives the large buffers back, where can_rest() and no read is under way; else it does nothing.
  // The next read waits with the small ones, and takes large ones when something came. What is
  // written meanwhile goes out through the small ones, in small records.
  void rest() noexcept
    requires rooms_hook<Hook>;

private:
  friend class detail::raising_op<stream_state, io::completion<std::size_t>>;
  friend class detail::raising_op<stream_state, io::outcome<void>>;
  friend class detail::receive_op<stream_state>;
  friend class detail::copying_op<stream_state>;
  enum class next : std::uint8_t { progressed, data, need_input, need_room, closed, failed };

  // The awaiter of wait_for_pump(), registered with the token while it waits.
  struct pump_wait : io::cancel_registration {
    pump_wait(stream_state& of, io::cancel_token by, std::coroutine_handle<>& slot) noexcept
        : state(of), token(by), place{&slot} {}
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> waiter) noexcept;
    void await_resume() noexcept {
      this->unregister();
      place.await_resume();
    }
    stream_state& state;
    io::cancel_token token;
    detail::slot_wait place;
  };

  // Throws the failure `code` stands for: the alert's kind when the connection failed with
  // one and `code` is its class, else raise_failure's kind for the code. For the
  // operations' awaiters only.
  [[noreturn]] void raise_failure(io::error code) const;

  // The operations, each keeping its failures as codes (raising_op raises them).
  vtr::task<io::outcome<void>> run_handshake(io::cancel_token token);
  vtr::task<io::completion<std::size_t>> run_read(vtr::lease buffer, io::cancel_token token);
  vtr::task<io::completion<std::size_t>> run_write(vtr::lease buffer, io::cancel_token token,
                                                   io::write_mode mode);

  // What ends every read and wait before it looks at anything; empty while there is none.
  [[nodiscard]] std::optional<io::error> usable() const noexcept {
    if (closed_)
      return io::error::closed;
    return handshake_done_ ? std::nullopt : std::optional(io::error::not_connected);
  }
  // Opens what has come as far as wait(beyond, stop) needs it. True when that wait is over, and
  // `said` how then.
  bool is_over(std::size_t beyond, const io::cancel_token& stop,
               io::outcome<io::arrival>& said) noexcept;
  // The rest of such a wait, which was not over.
  vtr::task<void> run_wait(std::size_t beyond, io::cancel_token stop,
                           io::outcome<io::arrival>& said);
  // Waits for the transport's next bytes. What is here is made small first (received_records).
  // `for_room`: beside what lies there already, until the pump makes room in `out`.
  auto wait_below(io::cancel_token token, bool for_room = false) {
    return detail::below_wait<decltype(inner_.wait(std::size_t{}, token))>(
        room_wait_, [&] { return begin_wait(token, for_room); });
  }
  auto begin_wait(io::cancel_token token, bool for_room) {
    received_.settle();
    if (for_room)
      return inner_.wait(inner_.data().size(), room_wait_.emplace(token).token());
    if constexpr (read_wait_hook<Hook>) // decision 0244 amendment A4
      hook_.reading(read_wait_now());
    return inner_.wait(std::size_t{}, token);
  }

  // The transport's read and write, through the boundary (detail::transport_op).
  auto transport_read(vtr::lease buffer, io::cancel_token token) {
    return detail::transport_op<decltype(inner_.read(std::move(buffer), token))>(
        std::in_place, [&] { return inner_.read(std::move(buffer), token); });
  }
  auto transport_write(vtr::lease buffer, io::cancel_token token, io::write_mode mode) {
    return detail::transport_op<decltype(inner_.write(std::move(buffer), token, mode))>(
        std::in_place, [&] { return inner_.write(std::move(buffer), token, mode); });
  }
  // The transport's shutdown, through the same boundary: its failure is not kept (the
  // stream is then closed or failed, which the next operation finds).
  void transport_shutdown() noexcept;

  // Waits in `slot` for the pump to make progress; a cancellation of `token` meanwhile cancels
  // the pump's transport write, and the pump then wakes us. No coroutine: a write has taken
  // bytes when it waits, and could not say how many if a frame were refused it here.
  pump_wait wait_for_pump(io::cancel_token token, std::coroutine_handle<>& slot) noexcept {
    return {*this, token, slot};
  }
  next advance() noexcept;
  // Reads more of the transport into `in`, which has room. Its end is a truncation, but for a
  // read that waits `for_room` in `out`: that one ends without a failure, and keeps the
  // transport's for later.
  vtr::task<io::outcome<void>> fill_input(io::cancel_token token, bool for_room = false);
  void drop_input(std::size_t count) noexcept;
  // The large buffers again, with what came into the small `in`.
  void wake() noexcept
    requires rooms_hook<Hook>;
  // The large `out` and `plain`, where `in` is large already and the small `out` holds nothing:
  // what is in it when the stream wakes goes out first. Text that waits in `plain` comes along.
  void widen_output() noexcept
    requires rooms_hook<Hook>;
  // What the next transport read waits for (read_wait): `in` holds the unread start of one
  // record when a read is needed.
  [[nodiscard]] read_wait read_wait_now() const noexcept;
  void ensure_pump() noexcept;
  void lose_output() noexcept;
  // `n` more bytes in `out` that nobody promised to follow with more.
  void queued(std::size_t n) noexcept {
    due_ = q_len_ += n;
    marks_out();
  }
  // Tells the hook how far `out` has been written, each time that more was.
  void marks_out() noexcept {
    if constexpr (rooms_hook<Hook>)
      hook_.used_out(q_len_);
  }
  // Whether `plain` has something that doesn't wait for more, or has no room for more.
  [[nodiscard]] bool sealing() const noexcept {
    return plain_len_ > promised_ || (plain_len_ != 0 && plain_len_ == plain_.size());
  }
  // Whether the transport must hear a level though nothing is left to send: a flush, or the
  // end of what it was given with io::more. (A shutdown says so by itself.)
  [[nodiscard]] bool owes_level() const noexcept {
    return !shutdown_wanted_ && (flush_wanted_ || (transport_waits_ && !more_follows_));
  }
  // The rest of `in`, for one read of the transport.
  [[nodiscard]] vtr::lease rest_of_in() noexcept {
    const std::span<std::byte> room = in_.subspan(in_len_);
    return owner_ != nullptr ? owner_->lend(room) : vtr::lease::borrow(room);
  }
  // What the transport is told of `out`'s bytes.
  [[nodiscard]] io::write_mode level_below() const noexcept;
  void fill_queue() noexcept;
  vtr::task<void> pump();

  Conn* conn_;
  Inner inner_;
  std::span<std::byte> in_, q_, plain_;
  input_owner* owner_; // of `in`, or null
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  static constexpr bool hooked = !std::same_as<Hook, no_pump_hook>;
  [[no_unique_address]] Hook hook_{}; // told by fill_queue and the pump (the file comment)
  // What has come, where the transport gives the receive contract; `in` and the four after it are
  // of the other transports.
  struct reads_into_in {};
  struct received : received_records {
    bool for_room = false; // is_over() stopped for room in `out`, and not for a record
  };
  [[no_unique_address]] std::conditional_t<receives, received, reads_into_in> received_;
  // `in`: bytes held; the application data opened in place (offset, length) and the
  // record's bytes to drop once it has been read.
  std::size_t in_len_ = 0, pend_off_ = 0, pend_len_ = 0, held_ = 0;
  // Bytes held in `out` and `plain`.
  std::size_t q_len_ = 0, plain_len_ = 0;
  // How many of `plain`'s last bytes were given with io::more since the last write without
  // it, and where in `out` the last byte ends that wasn't.
  std::size_t promised_ = 0, due_ = 0;
  io::cancel_source pump_cancel_; // cancels the pump's transport write
  // Ends the transport read of a read that waits for room in `out`, while it does.
  std::optional<io::linked_cancel_source> room_wait_;
  std::coroutine_handle<> writer_wait_{}, reader_wait_{}, drain_wait_{};
  // The failure of each direction as a code (an alert's is to_errc of alert_); set once.
  std::optional<io::error> in_error_, out_error_;
  // How a transport read failed beside a read that waited for room: told once, when `in` has no
  // more to give, and then the transport is asked again.
  std::optional<io::error> in_failed_;
  std::optional<alert> alert_;
  bool alert_from_peer_ = false;
  bool started_ = false, handshake_done_ = false, closed_ = false;
  bool peer_closed_ = false, reading_ = false;
  bool in_ended_ = false; // the transport's end, while `in` may still hold what came before it
  bool write_shut_ = false, shutdown_wanted_ = false, close_queued_ = false;
  bool transport_shut_ = false, flush_wanted_ = false, pump_running_ = false;
  bool alert_pending_ = false;
  // The caller's last write was io::more, and the last one below: each side waits for more.
  bool more_follows_ = false, transport_waits_ = false;
};

} // namespace vtr::tls

#include <vtr/tls_stream/detail/stream_state.hpp>
