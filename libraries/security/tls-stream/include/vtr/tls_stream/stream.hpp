// TLS over any io::byte_stream (phase 10). tls::stream is itself an io::byte_stream, so a
// protocol written against the concept (http) runs over TLS unchanged: the composition
// runs the handshake, then hands the stream over.
//
//   tls::server<P, Signer> conn(cfg, storage);
//   tls::stream_state st(conn, std::move(tcp), {.in = in, .out = out, .plain = plain});
//   if (co_await st.handshake(stop))
//     co_await http::serve_connection(st.handle(), ...);
//   st.close();
//   co_await st.quiesce(); // before `st` and its buffers go
//
// The state (stream_state) owns the transport and refers to the TLS connection (a
// tls::client or tls::server, sans-I/O) and to three caller buffers:
//   in     received records; at least max_record (5 + 2^14 + 256) bytes, the largest a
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
// writes them to the transport, so with the transport idle a write leaves at once and
// writes made while it is busy are coalesced (Nagle's algorithm, a record at a time).
// The options (decision 0027) take effect when the whole region is accepted:
//   none     as above: the bytes leave once the transport has taken what went before.
//   flush    the write completes once everything written so far has been sealed and
//            accepted by the transport, the last transport write carrying `flush`.
//   flush_and_shutdown_write  as flush, then close_notify (RFC 8446 6.1) in the same
//            transport write as the last record, with flush_and_shutdown_write (TCP: the
//            FIN rides with it). Later writes fail with invalid_argument; reading goes on
//            (TLS 1.3 half-close).
// shutdown_write() does the same without data: the pump sends what is held, then
// close_notify, then the transport's shutdown. A write waits while `plain` is full.
// Canceling a write that waits for the transport cancels the transport write in flight:
// part of a record may have gone, so the stream's output ends (later writes fail with
// error::canceled; close it).
//
// Reading. read() returns application data from the records received, as much as the
// lease's spare room takes (the rest stays for the next read). 0 (EOF) means the peer's
// close_notify arrived; a transport EOF without it is a truncation (RFC 8446 6.1) and
// fails with connection_reset. A failed connection (an alert sent or received) fails reads
// with connection_aborted (our alert) or connection_reset (the peer's); alert() names it.
// A KeyUpdate or alert the connection answers while reading goes out through the pump.
// A read canceled by its token returns canceled with its lease untouched and the stream
// usable; destroying a read's awaiter while it waits on the transport abandons the
// transport read (the transport may still write into `in`), so later reads fail.
// A read or handshake that waits for room in `out` (the transport has not taken what the
// connection must send first, such as the answers to a peer's KeyUpdates while that peer
// does not read) observes its token as a waiting write does: a cancellation cancels the
// transport write in flight, the operation completes with canceled, and the stream's
// output ends. The handshake's failure path, waiting for its alert to go out, ends the
// same way and returns the failure.
//
// close() closes the transport at once: operations in flight complete with errors, and
// without a prior shutdown the peer sees the transport end without close_notify (an
// abort, which it detects as a truncation). A graceful end is shutdown_write() or a write
// with flush_and_shutdown_write first. The state must outlive every operation and the
// pump: await quiesce() after close() before destroying it (the destructor panics if
// the pump is still running).
//
// Frames: the state's coroutines (read, write, handshake, the pump) take their frames
// from `Frames` (decision 0040); the pump's starter frame from the default pool.
// One read and one write may be in flight at once, as on any byte_stream.
#pragma once

#include <algorithm>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/frame.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/tls/connection.hpp>
#include <vtr/tls/record.hpp>

namespace vtr::tls {

// What the adapter needs of a connection: tls::client and tls::server.
template <class C>
concept stream_connection = requires(C& c, std::span<std::byte> b, std::span<const std::byte> d) {
  { c.receive(b, b) } -> std::same_as<step>;
  { c.write(d, b) } -> std::same_as<result<write_step>>;
  { c.close(b) } -> std::same_as<result<std::size_t>>;
  { c.connected() } -> std::convertible_to<bool>;
};

struct stream_buffers {
  std::span<std::byte> in;
  std::span<std::byte> out;
  std::span<std::byte> plain;
};

template <stream_connection Conn, io::byte_stream Inner, class Frames>
class stream_state;

namespace detail {

// An operation as an awaiter: a task awaited at once (the io concepts take awaiters with
// await_ready/await_resume, which vtr::task, awaited by co_await, does not have).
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
  T await_resume() noexcept { return t_.handle().promise().take(); }

private:
  vtr::task<T> t_;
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

// The byte_stream: a handle to a stream_state.
template <stream_connection Conn, io::byte_stream Inner, class Frames = vtr::alloc::default_pool>
class stream {
public:
  using state_type = stream_state<Conn, Inner, Frames>;
  stream() noexcept = default;
  explicit stream(state_type& s) noexcept : s_(&s) {}
  stream(stream&& o) noexcept : s_(std::exchange(o.s_, nullptr)) {}
  stream& operator=(stream&& o) noexcept {
    if (this != &o) {
      close();
      s_ = std::exchange(o.s_, nullptr);
    }
    return *this;
  }
  ~stream() { close(); }

  detail::task_op<io::completion<std::size_t>> read(vtr::lease l, io::cancel_token t = {}) {
    return detail::task_op<io::completion<std::size_t>>(s_->read(std::move(l), t));
  }
  detail::task_op<io::completion<std::size_t>> write(vtr::lease l, io::cancel_token t = {},
                                                     io::write_option o = io::write_option::none) {
    return detail::task_op<io::completion<std::size_t>>(s_->write(std::move(l), t, o));
  }
  io::result<void> shutdown_write() {
    return s_ ? s_->shutdown_write() : std::unexpected(io::error::closed);
  }
  void close() {
    if (s_)
      s_->close();
  }
  [[nodiscard]] state_type* state() const noexcept { return s_; }

private:
  state_type* s_ = nullptr;
};

template <stream_connection Conn, io::byte_stream Inner, class Frames = vtr::alloc::default_pool>
class stream_state {
public:
  // The smallest `out`: room for a record of plaintext's overhead, close_notify and what
  // a read may have to answer (a KeyUpdate, an alert), with `reserve` kept for the last.
  static constexpr std::size_t reserve = 128;
  static constexpr std::size_t min_out = reserve + 2 * (record_header_size + 1 + 16) + 64;

  stream_state(Conn& c, Inner inner, stream_buffers b,
               Frames& frames = vtr::default_frames) noexcept
      : conn_(&c), inner_(std::move(inner)), in_(b.in), q_(b.out), plain_(b.plain),
        frames_(frames) {
    VTR_ASSERT(in_.size() >= max_record);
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
  [[nodiscard]] tls::stream<Conn, Inner, Frames> handle() noexcept {
    return tls::stream<Conn, Inner, Frames>(*this);
  }
  [[nodiscard]] Conn& connection() noexcept { return *conn_; }
  [[nodiscard]] Inner& transport() noexcept { return inner_; }
  // The alert that ended the connection (sent, or with peer_failed() received); nullopt
  // while it has not failed.
  [[nodiscard]] std::optional<alert> failure() const noexcept { return alert_; }
  [[nodiscard]] bool peer_failed() const noexcept { return alert_from_peer_; }
  [[nodiscard]] bool handshake_done() const noexcept { return handshake_done_; }

  // Runs the handshake (a client first sends its ClientHello). Fails with the transport's
  // error, connection_reset when the transport ends or the peer's alert ends it, or
  // connection_aborted when ours does (failure() names the alert; it has been sent when
  // the transport took it).
  vtr::task<io::result<void>> handshake(io::cancel_token t = {}) {
    if (handshake_done_ || started_)
      co_return std::unexpected(io::error::invalid_argument);
    started_ = true;
    if constexpr (requires(Conn& c, std::span<std::byte> o) {
                    { c.start(o) } -> std::same_as<result<std::size_t>>;
                  }) {
      auto n = conn_->start(q_.subspan(q_len_));
      if (!n) {
        alert_ = n.error();
        co_return std::unexpected(io::error::connection_aborted);
      }
      q_len_ += *n;
      ensure_pump();
    }
    while (!conn_->connected()) {
      switch (advance()) {
      case next::progressed:
      case next::data:
        continue;
      case next::need_room:
        if (!t.requested())
          co_await wait_for_pump(t, reader_wait_);
        if (t.requested())
          co_return std::unexpected(io::error::canceled);
        continue;
      case next::need_input:
        if (auto r = co_await fill_input(t); !r)
          co_return std::unexpected(r.error());
        continue;
      case next::closed:
        co_return std::unexpected(io::error::connection_reset);
      case next::failed:
        // The alert goes out before the caller closes; a cancellation meanwhile cancels
        // the transport write (the pump then stops).
        while (pump_running_)
          co_await wait_for_pump(t, drain_wait_);
        co_return std::unexpected(*in_error_);
      }
    }
    handshake_done_ = true;
    co_return io::result<void>{};
  }

  // Completes when nothing is being sent (the pump has stopped).
  vtr::task<void> quiesce() {
    while (pump_running_) {
      detail::slot_wait w{&drain_wait_};
      co_await w;
    }
  }

  vtr::task<io::completion<std::size_t>> read(vtr::lease l, io::cancel_token t) {
    if (closed_)
      co_return io::completion<std::size_t>{std::unexpected(io::error::closed), std::move(l)};
    if (!handshake_done_)
      co_return io::completion<std::size_t>{std::unexpected(io::error::not_connected),
                                            std::move(l)};
    if (l.tailroom() == 0)
      co_return io::completion<std::size_t>{std::unexpected(io::error::invalid_argument),
                                            std::move(l)};
    for (;;) {
      if (pend_len_ != 0) {
        const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(pend_len_, l.tailroom()));
        std::memcpy(l.append(n).data(), in_.data() + pend_off_, n);
        pend_off_ += n;
        pend_len_ -= n;
        if (pend_len_ == 0)
          drop_input(std::exchange(held_, 0));
        co_return io::completion<std::size_t>{n, std::move(l)};
      }
      if (peer_closed_)
        co_return io::completion<std::size_t>{std::size_t{0}, std::move(l)};
      if (in_error_)
        co_return io::completion<std::size_t>{std::unexpected(*in_error_), std::move(l)};
      switch (advance()) {
      case next::progressed:
      case next::data:
      case next::closed:
      case next::failed:
        continue; // handled at the top
      case next::need_room:
        if (!t.requested())
          co_await wait_for_pump(t, reader_wait_);
        if (t.requested())
          co_return io::completion<std::size_t>{std::unexpected(io::error::canceled), std::move(l)};
        continue;
      case next::need_input:
        if (auto r = co_await fill_input(t); !r) {
          if (in_error_)
            continue; // the stream's own end (truncation)
          co_return io::completion<std::size_t>{std::unexpected(r.error()), std::move(l)};
        }
        continue;
      }
    }
  }

  vtr::task<io::completion<std::size_t>> write(vtr::lease l, io::cancel_token t,
                                               io::write_option o) {
    if (closed_)
      co_return io::completion<std::size_t>{std::unexpected(io::error::closed), std::move(l)};
    if (!handshake_done_)
      co_return io::completion<std::size_t>{std::unexpected(io::error::not_connected),
                                            std::move(l)};
    if (write_shut_)
      co_return io::completion<std::size_t>{std::unexpected(io::error::invalid_argument),
                                            std::move(l)};
    if (out_error_)
      co_return io::completion<std::size_t>{std::unexpected(*out_error_), std::move(l)};
    const auto data = l.bytes();
    std::size_t done = 0;
    for (;;) {
      const std::size_t k = std::min(data.size() - done, plain_.size() - plain_len_);
      std::memcpy(plain_.data() + plain_len_, data.data() + done, k);
      plain_len_ += k;
      done += k;
      if (done == data.size())
        break;
      ensure_pump(); // `plain` is full: wait for the pump to seal it
      if (out_error_ || t.requested())
        break;
      if (pump_running_)
        co_await wait_for_pump(t, writer_wait_);
      if (out_error_ || t.requested())
        break;
    }
    if (out_error_)
      co_return io::completion<std::size_t>{std::unexpected(*out_error_), std::move(l)};
    if (done < data.size()) // canceled while waiting for room
      co_return done
          ? io::completion<std::size_t>{done, std::move(l)}
          : io::completion<std::size_t>{std::unexpected(io::error::canceled), std::move(l)};
    if (o == io::write_option::flush)
      flush_wanted_ = true;
    else if (o == io::write_option::flush_and_shutdown_write)
      write_shut_ = shutdown_wanted_ = true;
    ensure_pump();
    if (o != io::write_option::none) {
      while (pump_running_ && !out_error_ && !t.requested())
        co_await wait_for_pump(t, writer_wait_);
      if (out_error_)
        co_return io::completion<std::size_t>{std::unexpected(*out_error_), std::move(l)};
      if (pump_running_) // canceled; the bytes are queued, the shutdown asked for
        co_return io::completion<std::size_t>{std::unexpected(io::error::canceled), std::move(l)};
    }
    co_return io::completion<std::size_t>{done, std::move(l)};
  }

  io::result<void> shutdown_write() {
    if (closed_)
      return std::unexpected(io::error::closed);
    if (!handshake_done_)
      return std::unexpected(io::error::not_connected);
    if (out_error_)
      return std::unexpected(*out_error_);
    write_shut_ = shutdown_wanted_ = true;
    ensure_pump();
    return {};
  }

  void close() {
    if (closed_)
      return;
    closed_ = true;
    inner_.close();
  }

  // Sends a KeyUpdate (RFC 8446 4.6.3), with update_requested when `ask_peer`, after the
  // records already sealed (plaintext still held is sealed under the new key).
  // no_buffer_space when `out` has no room for it now.
  io::result<void> update_key(bool ask_peer)
    requires requires(Conn& c, std::span<std::byte> o) { c.update_key(true, o); }
  {
    if (closed_)
      return std::unexpected(io::error::closed);
    if (!handshake_done_)
      return std::unexpected(io::error::not_connected);
    if (write_shut_)
      return std::unexpected(io::error::invalid_argument);
    if (out_error_)
      return std::unexpected(*out_error_);
    if (q_.size() - q_len_ < 2 * reserve)
      return std::unexpected(io::error::no_buffer_space);
    auto n = conn_->update_key(ask_peer, q_.subspan(q_len_, q_.size() - q_len_ - reserve));
    if (!n)
      return std::unexpected(io::error::invalid_argument);
    q_len_ += *n;
    ensure_pump();
    return {};
  }

private:
  enum class next : std::uint8_t { progressed, data, need_input, need_room, closed, failed };

  struct cancel_link : io::cancel_registration {
    stream_state* s = nullptr;
  };

  // Waits in `slot` for the pump to make progress; a cancellation of `t` meanwhile cancels
  // the pump's transport write (the callback may not resume anything: the transport
  // completes the write from its poll, and the pump then wakes us). A token canceled
  // already cancels it at once.
  vtr::task<void> wait_for_pump(io::cancel_token t, std::coroutine_handle<>& slot) {
    cancel_link link;
    link.s = this;
    if (t.requested())
      pump_cancel_.request_cancel();
    else
      (void)t.register_callback(link, [](io::cancel_registration* r) noexcept {
        static_cast<cancel_link*>(r)->s->pump_cancel_.request_cancel();
      });
    detail::slot_wait w{&slot};
    co_await w;
  }

  // Processes what `in` holds: at most one record.
  next advance() noexcept {
    // During the handshake a flight must fit `out` whole: wait for it to empty first.
    // After it, keep room for what a record may make us answer.
    if ((!handshake_done_ && q_len_ != 0) || q_.size() - q_len_ < reserve) {
      ensure_pump();
      if (pump_running_)
        return next::need_room;
      if (out_error_) {
        in_error_ = *out_error_;
        return next::failed;
      }
    }
    const step st = conn_->receive(in_.first(in_len_), q_.subspan(q_len_));
    q_len_ += st.written;
    if (st.written != 0)
      ensure_pump();
    switch (st.what) {
    case event::data: {
      const auto at = static_cast<std::size_t>(st.data.data() - in_.data());
      VTR_ASSERT(at + st.data.size() <= in_len_); // opened in place
      pend_off_ = at;
      pend_len_ = st.data.size();
      held_ = st.consumed; // dropped once the data has been read
      return next::data;
    }
    case event::peer_closed:
      peer_closed_ = true;
      drop_input(st.consumed);
      return next::closed;
    case event::failed:
      alert_ = st.error;
      alert_from_peer_ = st.from_peer;
      in_error_ = st.from_peer ? io::error::connection_reset : io::error::connection_aborted;
      // Writes fail from now on; our alert (if written) still goes out after what was
      // queued before it, and then nothing more (6.2).
      if (!out_error_)
        out_error_ = *in_error_;
      drop_input(st.consumed);
      if (!st.from_peer && st.written != 0) {
        alert_pending_ = true;
        ensure_pump();
      }
      return next::failed;
    default:
      break;
    }
    drop_input(st.consumed);
    if (st.what == event::none && st.consumed == 0 && st.written == 0)
      return next::need_input;
    return next::progressed;
  }

  // Reads more of the transport into `in`. A transport EOF here is a truncation.
  vtr::task<io::result<void>> fill_input(io::cancel_token t) {
    if (in_len_ == in_.size()) { // cannot happen: a record fits; the connection refuses more
      in_error_ = io::error::message_too_long;
      co_return std::unexpected(io::error::message_too_long);
    }
    if (reading_) { // a transport read was abandoned and may still write into `in`
      in_error_ = io::error::io_failure;
      co_return std::unexpected(io::error::io_failure);
    }
    vtr::lease l = vtr::lease::borrow(in_.subspan(in_len_));
    reading_ = true;
    auto c = co_await inner_.read(std::move(l), t);
    reading_ = false;
    if (!c.status)
      co_return std::unexpected(c.status.error());
    if (*c.status == 0) {
      in_error_ = io::error::connection_reset; // no close_notify: truncated (6.1)
      co_return std::unexpected(io::error::connection_reset);
    }
    in_len_ += *c.status;
    co_return io::result<void>{};
  }

  void drop_input(std::size_t n) noexcept {
    if (n == 0)
      return;
    std::memmove(in_.data(), in_.data() + n, in_len_ - n);
    in_len_ -= n;
  }

  void ensure_pump() noexcept {
    if (pump_running_ || closed_)
      return;
    if (out_error_ && !alert_pending_)
      return;
    if (q_len_ == 0 && plain_len_ == 0 && !(shutdown_wanted_ && !transport_shut_))
      return;
    pump_running_ = true;
    vtr::start_detached(pump());
  }

  // Seals held plaintext into `out` (leaving `reserve`), then close_notify when asked
  // and everything before it is sealed.
  void fill_queue() noexcept {
    if (alert_pending_)
      return; // failed: only the alert already queued goes out
    if (plain_len_ != 0 && q_.size() - q_len_ > reserve) {
      auto w =
          conn_->write(plain_.first(plain_len_), q_.subspan(q_len_, q_.size() - q_len_ - reserve));
      if (!w) {
        out_error_ = io::error::connection_aborted;
        return;
      }
      q_len_ += w->written;
      std::memmove(plain_.data(), plain_.data() + w->consumed, plain_len_ - w->consumed);
      plain_len_ -= w->consumed;
    }
    if (plain_len_ == 0 && shutdown_wanted_ && !close_queued_) {
      close_queued_ = true;
      if (auto n = conn_->close(q_.subspan(q_len_)))
        q_len_ += *n;
    }
  }

  vtr::task<void> pump() {
    for (;;) {
      if (pump_cancel_.requested() && !out_error_)
        out_error_ = io::error::canceled;
      if (out_error_ && !alert_pending_)
        break;
      const std::size_t before = plain_len_;
      fill_queue();
      if (plain_len_ < before)
        detail::wake(writer_wait_); // room in `plain`
      if (out_error_ && !alert_pending_)
        break;
      if (q_len_ == 0)
        break;
      const bool last = plain_len_ == 0 && (!shutdown_wanted_ || close_queued_);
      io::write_option o = io::write_option::none;
      if (last && shutdown_wanted_ && !alert_pending_)
        o = io::write_option::flush_and_shutdown_write;
      else if (last && (flush_wanted_ || alert_pending_))
        o = io::write_option::flush;
      vtr::lease l = vtr::lease::borrow(q_.first(q_len_));
      l.set_region(0, static_cast<std::uint32_t>(q_len_));
      auto c = co_await inner_.write(std::move(l), pump_cancel_.token(), o);
      if (!c.status) {
        if (!out_error_)
          out_error_ = c.status.error();
        alert_pending_ = false;
        break;
      }
      const std::size_t n = *c.status;
      std::memmove(q_.data(), q_.data() + n, q_len_ - n);
      q_len_ -= n;
      if (q_len_ == 0 && o == io::write_option::flush_and_shutdown_write)
        transport_shut_ = true;
      if (q_len_ == 0 && o == io::write_option::flush)
        flush_wanted_ = false;
      if (q_len_ == 0 && alert_pending_) {
        alert_pending_ = false; // the alert is out; nothing more is sent (6.2)
        break;
      }
      detail::wake(reader_wait_); // room in `out`
      detail::wake(writer_wait_);
    }
    if (out_error_) {
      q_len_ = 0;
      plain_len_ = 0;
    } else if (shutdown_wanted_ && !transport_shut_) {
      // close_notify could not be made (the connection had closed its side already):
      // the transport's shutdown still follows.
      transport_shut_ = true;
      if (!closed_)
        (void)inner_.shutdown_write();
    }
    pump_running_ = false;
    // Nothing of the state is touched after the first resume: a woken coroutine may end
    // the state's life (quiesce()).
    auto w = std::exchange(writer_wait_, {});
    auto r = std::exchange(reader_wait_, {});
    auto d = std::exchange(drain_wait_, {});
    if (w)
      w.resume();
    if (r)
      r.resume();
    if (d)
      d.resume();
  }

  Conn* conn_;
  Inner inner_;
  std::span<std::byte> in_, q_, plain_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  std::size_t in_len_ = 0, pend_off_ = 0, pend_len_ = 0, held_ = 0;
  std::size_t q_len_ = 0, plain_len_ = 0;
  io::cancel_source pump_cancel_;
  std::coroutine_handle<> writer_wait_{}, reader_wait_{}, drain_wait_{};
  std::optional<io::error> in_error_, out_error_;
  std::optional<alert> alert_;
  bool alert_from_peer_ = false;
  bool started_ = false, handshake_done_ = false, closed_ = false;
  bool peer_closed_ = false, reading_ = false;
  bool write_shut_ = false, shutdown_wanted_ = false, close_queued_ = false;
  bool transport_shut_ = false, flush_wanted_ = false, pump_running_ = false;
  bool alert_pending_ = false;
};

} // namespace vtr::tls
