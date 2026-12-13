// HTTP/1.1 client with pipelining (decision 0052): several coroutines share one
// connection, each with its own request, and several requests are in flight at once.
//
//   http::pipelined_client<Stream, Timers, sync::wait_list> c(stream, timers, ex, pool, cfg, st);
//   auto r = co_await c.begin("GET", "/a", "example.com");  // waits for send ownership
//   co_await r->finish();                                   // batched or sent
//   auto head = co_await r->receive();                      // in request order
//   for (;;) { auto piece = co_await r->read(); ... empty at the end }
//
// Sending. A request holds send ownership from begin() until finish() (or its
// destruction); writers wait for it in FIFO order (`Waits`, a wait queue such as
// sync::wait_list: http names no executor). The head is written into the connection's
// writable buffer at the first body write, flush() or finish(); its framing is
// Content-Length when declared with set_content_length, none when finish() comes before
// any body write, chunked otherwise. Body writes copy into the buffer (write), or send
// the caller's bytes in place with what is buffered as one gather write when they do not
// fit (write_borrowed, and write(lease), which keeps the lease until the send completes).
// At finish() the bytes are sent at once unless another writer already waits and the
// buffer is below `batch_target` (and fewer than `handoff_budget` handoffs ran since the
// last send): then ownership passes on and the next message is appended. flush() always
// sends. Two buffers: the writable one and the one in flight; one send at a time; a
// writer that needs to send while one is in flight waits for it (backpressure).
//
// Positions: serialized, submitted and completed bytes of the plaintext stream. flush()
// waits until its call's serialized position has completed, wait_for_sent() until the
// request's last byte has. A coroutine that needs bytes on the wire sends them itself
// (finish, flush, wait_for_sent, a body write that does not fit, and receive() for a
// request still buffered), so a batch left by a writer that went away is sent by
// whoever awaits it.
//
// Flush reservation: wait_for_flush_ready() (the owner) waits until no send is in flight
// and reserves the next submission; nothing else submits while it is held, and the
// owner's next flush() or finish() sends at once. It is released by that submission, by
// finish(), or by the request's destruction. It promises a local send can start, not
// transmission.
//
// Receiving: responses are read in request order; a request's receive() waits until its
// response is next. A request destroyed before its response was read has it drained by
// the next receiver (within max_drain bytes and drain_timeout, else the connection is
// retired). Responses are parsed as by http::client (1xx skipped, bodies borrowed from
// the connection buffer until the next read). The head (with its trailers) stays valid
// until the empty read that ends the body and the caller's next suspension.
//
// Eligibility: at most MaxOutstanding requests in flight; no request starts after a
// non-idempotent one (RFC 9110 9.2.2) until its final status has arrived. Nothing is
// retried: retry_safe() says whether a failed request may be sent again on a new
// connection (RFC 9112 9.3.1).
//
// Expect: 100-continue: begin(..., {.expect_continue = true}); wait_continue() sends the
// head alone and waits for 100 (or a final response) at most continue_timeout. A final
// response that arrives while the body is being written stops the upload (writes return
// false, upload_stopped() is true): finish() then ends a chunked body with its last
// chunk, and a length-framed body that cannot be completed retires the connection once
// the response has been read.
//
// Failure: Connection: close (after that response), EOF, Upgrade (101), a malformed
// response or a failed send retires the connection: every waiter returns an error.
//
// Timing (Clock not void, a time::clock): each request records the twelve boundaries of
// request_timing. One clock reading per send stamps every request the send covers; a
// partial completion stamps only those whose bytes it confirmed. With Clock = void no
// clock is read and the request handle and slots carry nothing for it.
//
// Requests must be destroyed before the client. Frames: every member coroutine (begin,
// the writes, finish, flush, the waits, receive, read) takes its frame from `Frames`;
// a send started inside another adds one write frame (io::write_all_gather when the
// stream has no write_gather).
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/http/client.hpp>
#include <vtr/http/detail/request_head.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http/prepared.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/gather.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::http {

// A FIFO of waiters with cancellation, whose wakeups resume waiters later (posted), never
// inside wake_one(): sync::wait_list. Waiters are intrusive (`waiter_type` in the
// awaiting frame); a canceled waiter is unlinked at once and resumed with `canceled`.
template <class W>
concept wait_queue =
    requires(W& q, typename W::waiter_type& w, std::coroutine_handle<> h, io::cancel_token t) {
      { q.enqueue(w, h, t) } -> std::same_as<bool>;
      { q.wake_one() } -> std::same_as<typename W::waiter_type*>;
      { q.empty() } -> std::convertible_to<bool>;
      W::abandon(w);
      { W::woken_not_run(w) } -> std::convertible_to<bool>;
      { w.granted } -> std::convertible_to<bool>;
      { w.canceled } -> std::convertible_to<bool>;
    };

struct pipeline_config : client_config {
  // finish() sends rather than hand off once this many bytes are buffered.
  std::uint32_t batch_target = 2048;
  // Consecutive handoffs without a send: a chain of writers cannot hold bytes back longer.
  std::uint32_t handoff_budget = 8;
  // Sends a completing sender makes in a row for writers that wait for one.
  std::uint32_t send_rounds = 2;
  // An abandoned request's response is drained within these, or the connection retired.
  std::uint64_t max_drain = 64 * 1024;
  time::duration drain_timeout = time::seconds(5);
  // How long wait_continue() waits for 100 Continue before the body is sent anyway.
  time::duration continue_timeout = time::seconds(1);

  // Refuses what client_config::valid refuses, no batch target or send rounds, and a
  // drain or continue timeout that is not positive. begin() fails with invalid_argument
  // when the config is not valid.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return client_config::valid() && batch_target > 0 && send_rounds > 0 &&
           drain_timeout > time::duration{} && continue_timeout > time::duration{};
  }
};

struct pipeline_stats : client_stats {
  std::uint64_t sends = 0, // submissions to the stream (a gather counts once)
      handoffs = 0,        // finish() passed ownership on without sending
      send_waits = 0,      // waits for a send in flight (backpressure)
      drained = 0,         // abandoned responses read and dropped
      retired = 0,         // connections retired
      early_responses = 0, // final responses that arrived during the upload
      continue_timeouts = 0;
};

// The note's twelve boundaries (decision 0052); instant::min() until stamped.
// first_response_byte is when the receiver first attributed a byte to the response (an
// observation, not the arrival).
struct request_timing {
  time::instant send_requested = time::instant::min(), send_acquired = time::instant::min(),
                first_byte_serialized = time::instant::min(),
                last_byte_serialized = time::instant::min(),
                first_send_started = time::instant::min(), last_send_started = time::instant::min(),
                first_send_completed = time::instant::min(),
                last_send_completed = time::instant::min(),
                first_response_byte = time::instant::min(), receive_acquired = time::instant::min(),
                last_response_byte = time::instant::min(), receive_finished = time::instant::min();
};

struct begin_options {
  bool expect_continue = false;
};

enum class continue_result : std::uint8_t {
  proceed,       // 100 Continue arrived: send the body
  timed_out,     // none within continue_timeout: send the body anyway (RFC 9110 10.1.1)
  final_response // the server answered: receive() returns it; the body is not wanted
};

namespace detail {
template <class Clock>
struct timing_store {
  request_timing t;
};
template <>
struct timing_store<void> {};
template <class Clock>
struct clock_holder {
  Clock* c = nullptr;
};
template <>
struct clock_holder<void> {};
template <bool On, class T>
struct maybe_ptr {
  T* p = nullptr;
};
template <class T>
struct maybe_ptr<false, T> {};

// What the client keeps per request in flight, without timing.
struct pipeline_slot_base {
  std::uint64_t begin_pos = 0, end_pos = 0; // the message's bytes in the stream
  std::uint32_t gen = 0;
  std::uint8_t stage = 0;     // free, writing, finished
  bool head_request = false;  // HEAD: the response has no body
  bool idempotent = true;     // RFC 9110 9.2.2
  bool final_seen = false;    // its final status has arrived
  bool early = false;         // ... while it was still being written
  bool owner_gone = false;    // its request was destroyed: drain its response
  bool response_done = false; // read (or drained) to its end
  bool taken = false;         // receive() returned its head
};
} // namespace detail

template <io::byte_stream Stream, io::timer_service Timers, wait_queue Waits,
          std::size_t MaxOutstanding = 8, class Clock = void,
          class Frames = vtr::alloc::default_pool>
class pipelined_client {
  static_assert(vtr::frame_allocator_source<Frames>);
  static_assert(MaxOutstanding >= 1 && MaxOutstanding <= 255);
  using waiter_t = typename Waits::waiter_type;
  static constexpr bool timed = !std::is_void_v<Clock>;
  enum stage : std::uint8_t { free_slot, writing, finished };
  enum class rstate : std::uint8_t { none, body, done };

public:
  static constexpr std::uint64_t unknown_length = ~std::uint64_t{0};
  static constexpr unsigned max_fields = 8;
  class request;

  struct slot : detail::pipeline_slot_base {
    [[no_unique_address]] detail::maybe_ptr<timed, request> handle; // where timing goes
  };

  // `ctx` constructs the wait queues (an exec::executor for sync::wait_list). `pool`
  // supplies the writable buffer, the one in flight, a gather table during a borrowed
  // write, the response buffer and a chunked response's trailers.
  template <class Ctx>
    requires(!timed)
  pipelined_client(Stream& s, Timers& t, Ctx& ctx, buffer_pool& pool, const pipeline_config& cfg,
                   pipeline_stats& stats, Frames& frames = vtr::default_frames) noexcept
      : s_(&s), t_(&t), pool_(&pool), cfg_(&cfg), stats_(&stats), frames_(frames), writers_(ctx),
        progress_(ctx) {}
  template <class Ctx, class C = Clock>
    requires(!std::is_void_v<C>)
  pipelined_client(Stream& s, Timers& t, Ctx& ctx, buffer_pool& pool, const pipeline_config& cfg,
                   pipeline_stats& stats, C& clock, Frames& frames = vtr::default_frames) noexcept
      : s_(&s), t_(&t), pool_(&pool), cfg_(&cfg), stats_(&stats), frames_(frames), clock_{&clock},
        writers_(ctx), progress_(ctx) {}
  pipelined_client(const pipelined_client&) = delete;

  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }

  // A request in flight: move-only; destroying it abandons what is left (see drop()).
  class request {
  public:
    request() noexcept = default;
    request(request&& o) noexcept
        : c_(std::exchange(o.c_, nullptr)), idx_(o.idx_), gen_(o.gen_), timing_(o.timing_) {
      relink();
    }
    request& operator=(request&& o) noexcept {
      if (this != &o) {
        reset();
        c_ = std::exchange(o.c_, nullptr);
        idx_ = o.idx_;
        gen_ = o.gen_;
        timing_ = o.timing_;
        relink();
      }
      return *this;
    }
    request(const request&) = delete;
    ~request() { reset(); }
    // Abandons the request now (as destruction does).
    void reset() noexcept {
      if (c_)
        std::exchange(c_, nullptr)->drop(idx_, gen_);
    }

    // A field (validated); name and value are borrowed until the head is written. False
    // when invalid, owned by the client, or the head would exceed max_request_head.
    bool add_field(std::string_view name, std::string_view value) noexcept {
      return c_ && c_->add_field(*this, name, value);
    }
    bool set_content_length(std::uint64_t n) noexcept {
      return c_ && c_->set_content_length(*this, n);
    }
    vtr::task<bool> write(std::string_view s) {
      return c_->write_copy(*this, std::as_bytes(std::span(s.data(), s.size())));
    }
    vtr::task<bool> write(std::span<const std::byte> d) { return c_->write_copy(*this, d); }
    // The caller's bytes, valid until this completes; sent in place when they do not fit.
    vtr::task<bool> write_borrowed(std::span<const std::byte> d) {
      return c_->write_borrowed(*this, d);
    }
    // An owned buffer: copied when it fits, else sent in place and dropped after.
    vtr::task<bool> write(vtr::lease l) { return c_->write_lease(*this, std::move(l)); }
    vtr::task<bool> flush() { return c_->flush(*this); }
    vtr::task<bool> wait_for_flush_ready(io::cancel_token t = {}) {
      return c_->wait_for_flush_ready(*this, t);
    }
    vtr::task<bool> finish() { return c_->finish(*this); }
    vtr::task<bool> wait_for_sent() { return c_->wait_for_sent(*this); }
    vtr::task<io::result<continue_result>> wait_continue() { return c_->wait_continue(*this); }
    vtr::task<io::result<const response_head*>> receive() { return c_->receive(*this); }
    vtr::task<io::result<std::span<const std::byte>>> read() { return c_->read(*this); }

    [[nodiscard]] bool upload_stopped() const noexcept {
      return c_ && c_->slots_[idx_].gen == gen_ && c_->slot_of(*this).early;
    }
    // Whether the request may be sent again on a new connection after a failure:
    // idempotent, or none of its bytes was submitted.
    [[nodiscard]] bool retry_safe() const noexcept {
      if (!c_ || c_->slots_[idx_].gen != gen_)
        return false;
      const slot& s = c_->slot_of(*this);
      return s.idempotent || c_->submitted_ <= s.begin_pos;
    }
    [[nodiscard]] const request_timing& timing() const noexcept
      requires timed
    {
      return timing_.t;
    }

  private:
    friend class pipelined_client;
    request(pipelined_client* c, std::uint32_t idx, std::uint32_t gen) noexcept
        : c_(c), idx_(idx), gen_(gen) {
      relink();
    }
    void relink() noexcept {
      if constexpr (timed) {
        if (c_ && c_->slots_[idx_].gen == gen_)
          c_->slots_[idx_].handle.p = this;
      }
    }
    pipelined_client* c_ = nullptr;
    std::uint32_t idx_ = 0, gen_ = 0;
    [[no_unique_address]] detail::timing_store<Clock> timing_;
  };

  // Waits for send ownership and eligibility, then starts a request (nothing is written
  // yet). Errors: invalid_argument (an invalid method, target or host, or a config that is
  // not valid), canceled, or the
  // connection's error once it is retired or closing.
  vtr::task<io::result<request>> begin(std::string_view method, std::string_view target,
                                       std::string_view host, begin_options o = {},
                                       io::cancel_token t = {}) {
    return start(method, target, host, {}, o, t);
  }
  vtr::task<io::result<request>> begin(const prepared_request& p, std::string_view host = {},
                                       begin_options o = {}, io::cancel_token t = {}) {
    return start(p.method, p.target, host, p.fields, o, t);
  }

  [[nodiscard]] bool broken() const noexcept { return broken_; }
  [[nodiscard]] io::error error() const noexcept { return err_; }
  [[nodiscard]] std::size_t outstanding() const noexcept { return count_; }
  struct positions {
    std::uint64_t serialized, submitted, completed;
  };
  [[nodiscard]] positions progress() const noexcept {
    return {serialized_, submitted_, completed_};
  }
  [[nodiscard]] const parse_error& parse_failure() const noexcept { return parser_.error(); }

private:
  // --- waiting ---------------------------------------------------------------------------

  // Send ownership: FIFO, handed to the oldest waiter. A grant whose waiter was destroyed
  // before it ran passes on.
  struct turn_awaiter {
    pipelined_client* c;
    io::cancel_token t;
    waiter_t w{};
    turn_awaiter(pipelined_client* cl, io::cancel_token tok) noexcept : c(cl), t(tok) {}
    turn_awaiter(const turn_awaiter&) = delete;
    ~turn_awaiter() {
      const bool lost = w.granted && Waits::woken_not_run(w);
      Waits::abandon(w);
      if (lost && !c->broken_)
        c->release_ownership();
    }
    bool await_ready() noexcept {
      if (c->broken_)
        return true;
      if (!c->owned_ && c->writers_.empty()) {
        c->owned_ = true;
        w.granted = true;
        return true;
      }
      return false;
    }
    bool await_suspend(std::coroutine_handle<> h) noexcept { return c->writers_.enqueue(w, h, t); }
    io::result<void> await_resume() noexcept {
      if (c->broken_)
        return std::unexpected(c->err_);
      if (w.granted)
        return {};
      return std::unexpected(io::error::canceled);
    }
  };
  // Waits for any change (a send completing, a response read, a slot freed).
  struct progress_awaiter {
    pipelined_client* c;
    io::cancel_token t;
    waiter_t w{};
    progress_awaiter(pipelined_client* cl, io::cancel_token tok) noexcept : c(cl), t(tok) {}
    progress_awaiter(const progress_awaiter&) = delete;
    ~progress_awaiter() { Waits::abandon(w); }
    bool await_ready() const noexcept { return false; }
    bool await_suspend(std::coroutine_handle<> h) noexcept { return c->progress_.enqueue(w, h, t); }
    io::result<void> await_resume() const noexcept {
      if (w.canceled)
        return std::unexpected(io::error::canceled);
      return {};
    }
  };
  progress_awaiter changed(io::cancel_token t = {}) noexcept { return {this, t}; }
  void notify() noexcept {
    while (progress_.wake_one()) {
    }
  }
  void release_ownership() noexcept {
    owned_ = false;
    grant_next();
    notify(); // those waiting for a batch to end look again
  }
  void grant_next() noexcept {
    if (!owned_ && !broken_ && writers_.wake_one())
      owned_ = true;
  }
  [[nodiscard]] bool can_start() const noexcept { return count_ < MaxOutstanding && unsafe_ == 0; }

  void retire(io::error e) noexcept {
    if (broken_)
      return;
    broken_ = true;
    err_ = e;
    ++stats_->retired;
    cur_.reset();
    reserved_ = false;
    while (writers_.wake_one()) {
    }
    notify();
  }

  // --- slots -----------------------------------------------------------------------------

  slot& slot_of(const request& r) noexcept { return slots_[r.idx_]; }
  const slot& slot_of(const request& r) const noexcept { return slots_[r.idx_]; }
  [[nodiscard]] bool live(const request& r) const noexcept {
    return r.c_ == this && slots_[r.idx_].gen == r.gen_ && slots_[r.idx_].stage != free_slot;
  }
  [[nodiscard]] bool owner(const request& r) const noexcept {
    return live(r) && owned_ && wslot_ == r.idx_ && slots_[r.idx_].stage == writing && !broken_;
  }
  void free_head_slot() noexcept {
    slot& s = slots_[first_];
    if (!s.idempotent && !s.final_seen)
      --unsafe_;
    s.stage = free_slot;
    ++s.gen;
    if constexpr (timed)
      s.handle.p = nullptr;
    first_ = (first_ + 1) % MaxOutstanding;
    --count_;
  }
  request_timing* timing_of(slot& s) noexcept {
    if constexpr (timed)
      return s.handle.p ? &s.handle.p->timing_.t : nullptr;
    else
      return nullptr;
  }
  [[nodiscard]] time::instant now() const noexcept {
    if constexpr (timed)
      return clock_.c->now();
    else
      return {};
  }
  // Stamps `first` (if unset) and `last` of every request with bytes in [from, to).
  void stamp(std::uint64_t from, std::uint64_t to, time::instant request_timing::* first,
             time::instant request_timing::* last, time::instant at) noexcept {
    if constexpr (timed) {
      for (std::uint32_t i = 0; i < count_; ++i) {
        slot& s = slots_[(first_ + i) % MaxOutstanding];
        const std::uint64_t end = s.stage == writing ? serialized_ : s.end_pos;
        if (s.begin_pos >= to || end <= from || end == s.begin_pos)
          continue;
        if (request_timing* tm = timing_of(s)) {
          if (tm->*first == time::instant::min())
            tm->*first = at;
          tm->*last = at;
        }
      }
    } else {
      (void)from, (void)to, (void)first, (void)last, (void)at;
    }
  }
  void stamp_one(slot& s, time::instant request_timing::* f, bool only_once = true) noexcept {
    if constexpr (timed) {
      if (request_timing* tm = timing_of(s))
        if (!only_once || tm->*f == time::instant::min())
          tm->*f = now();
    } else {
      (void)s, (void)f, (void)only_once;
    }
  }

  static bool idempotent_method(std::string_view m) noexcept {
    return m == "GET" || m == "HEAD" || m == "OPTIONS" || m == "TRACE" || m == "PUT" ||
           m == "DELETE";
  }

  vtr::task<io::result<request>> start(std::string_view method, std::string_view target,
                                       std::string_view host, prepared_view prepared,
                                       begin_options o, io::cancel_token t) {
    if (!detail::prepared_name_ok(method) || target.empty() ||
        detail::invalid_target_char(target) != target.size() || !detail::prepared_value_ok(host) ||
        host.find(' ') != std::string_view::npos ||
        (!prepared.empty() && prepared.use != prepared_for::request) ||
        (host.empty() && !prepared.has(has_host)) || !cfg_->valid())
      co_return std::unexpected(io::error::invalid_argument);
    const time::instant requested = now();
    {
      auto r = co_await turn_awaiter(this, t);
      if (!r)
        co_return std::unexpected(r.error());
    }
    // Ownership held: wait for a slot and for earlier non-idempotent requests' statuses,
    // draining an abandoned response that holds the last slot.
    while (!can_start()) {
      if (broken_)
        co_return std::unexpected(err_);
      if (closing_) {
        release_ownership();
        co_return std::unexpected(io::error::closed);
      }
      if (count_ == MaxOutstanding && slots_[first_].owner_gone && !receiving_) {
        co_await drain_head();
        continue;
      }
      if (auto w = co_await changed(t); !w) {
        if (!broken_)
          release_ownership();
        co_return std::unexpected(w.error());
      }
    }
    if (broken_)
      co_return std::unexpected(err_);
    if (closing_) {
      release_ownership();
      co_return std::unexpected(io::error::closed);
    }
    const std::uint32_t idx = (first_ + count_) % MaxOutstanding;
    slot& s = slots_[idx];
    const std::uint32_t gen = s.gen + 1;
    static_cast<detail::pipeline_slot_base&>(s) = {};
    s.gen = gen;
    s.stage = writing;
    s.begin_pos = s.end_pos = serialized_;
    s.head_request = method == "HEAD";
    s.idempotent = idempotent_method(method);
    if (!s.idempotent)
      ++unsafe_;
    ++count_;
    wslot_ = idx;
    method_ = method;
    target_ = target;
    host_ = host;
    prepared_ = prepared;
    field_count_ = 0;
    content_length_ = unknown_length;
    accepted_ = 0;
    head_emitted_ = false;
    expect_ = o.expect_continue;
    body_ = detail::request_body::none;
    ++stats_->requests;
    request r(this, idx, gen);
    if constexpr (timed) {
      r.timing_.t.send_requested = requested;
      r.timing_.t.send_acquired = now();
    } else {
      (void)requested;
    }
    if (!head_fits()) {
      // As if never begun: the slot and ownership go back.
      r.c_ = nullptr;
      undo_begin();
      co_return std::unexpected(io::error::invalid_argument);
    }
    co_return r;
  }
  // Takes back a request that wrote nothing (the newest slot).
  void undo_begin() noexcept {
    slot& s = slots_[wslot_];
    if (!s.idempotent && !s.final_seen)
      --unsafe_;
    s.stage = free_slot;
    ++s.gen;
    if constexpr (timed)
      s.handle.p = nullptr;
    --count_;
    if (reserved_) {
      reserved_ = false;
      notify();
    }
    release_ownership();
    notify();
  }

  [[nodiscard]] detail::request_head_parts parts() const noexcept {
    detail::request_head_parts p{method_, target_, host_, prepared_,
                                 std::span<const field>(fields_, field_count_)};
    p.body = body_;
    p.length = content_length_;
    p.expect_continue = expect_;
    return p;
  }
  [[nodiscard]] bool head_fits() const noexcept {
    return detail::request_head_size(parts()) + detail::max_framing_field <= cfg_->max_request_head;
  }
  bool add_field(request& r, std::string_view name, std::string_view value) noexcept {
    if (!owner(r) || head_emitted_ || field_count_ == max_fields ||
        !detail::prepared_name_ok(name) || !detail::prepared_value_ok(value) ||
        detail::owned_by_connection(name, prepared_for::request, 0) || iequal(name, "Host") ||
        iequal(name, "Expect"))
      return false;
    fields_[field_count_++] = {name, value};
    if (!head_fits()) {
      --field_count_;
      return false;
    }
    return true;
  }
  bool set_content_length(request& r, std::uint64_t n) noexcept {
    if (!owner(r) || head_emitted_)
      return false;
    content_length_ = n;
    return true;
  }

  // --- sending -----------------------------------------------------------------------------

  // A writable buffer with `n` bytes of room: the one being filled, or, when it is full,
  // a new one after sending it (waiting while a send is in flight).
  vtr::task<bool> ensure_room(std::size_t n) {
    for (;;) {
      if (broken_)
        co_return false;
      if (cur_.empty()) {
        cur_ = pool_->try_acquire();
        if (cur_.empty()) {
          retire(io::error::no_buffer_space);
          co_return false;
        }
      }
      if (cur_.tailroom() >= n)
        co_return true;
      if (cur_.capacity() < n) {
        retire(io::error::message_too_long);
        co_return false;
      }
      if (!co_await push(serialized_, reserved_))
        co_return false;
    }
  }
  void append(std::span<const std::byte> b) noexcept {
    if (!b.empty())
      std::memcpy(cur_.append(static_cast<std::uint32_t>(b.size())).data(), b.data(), b.size());
    serialized_ += b.size();
  }
  // Writes the head into the buffer once. `ending`: finish() before any body write.
  vtr::task<bool> emit_head(bool ending) {
    if (head_emitted_)
      co_return true;
    if (content_length_ != unknown_length)
      body_ = detail::request_body::length;
    else
      body_ = ending ? detail::request_body::none : detail::request_body::chunked;
    // No 100-continue expectation on a request without content (RFC 9110 10.1.1).
    if (body_ == detail::request_body::none ||
        (body_ == detail::request_body::length && content_length_ == 0))
      expect_ = false;
    const auto p = parts();
    const std::size_t n = detail::request_head_size(p);
    if (!co_await ensure_room(n))
      co_return false;
    detail::write_request_head(p, cur_.append(static_cast<std::uint32_t>(n)).data());
    serialized_ += n;
    head_emitted_ = true;
    stamp_one(slots_[wslot_], &request_timing::first_byte_serialized);
    co_return true;
  }
  // Every body write passes here: bytes beyond a declared Content-Length are refused
  // before any is sent and the connection retired (they would be read as the next
  // request); after an early final response the upload has stopped.
  bool admit(request& r, std::size_t n) noexcept {
    if (!owner(r) || slots_[r.idx_].early)
      return false;
    if (content_length_ != unknown_length &&
        (accepted_ > content_length_ || n > content_length_ - accepted_)) {
      retire(io::error::invalid_argument);
      return false;
    }
    accepted_ += n;
    return true;
  }
  vtr::task<bool> write_copy(request& r, std::span<const std::byte> data) {
    if (!admit(r, data.size()))
      co_return false;
    if (!co_await emit_head(false))
      co_return false;
    const bool chunked = body_ == detail::request_body::chunked;
    const std::size_t framing = chunked ? detail::max_chunk_line + 2 : 0;
    while (!data.empty()) {
      if (!co_await ensure_room(framing + 1))
        co_return false;
      const std::size_t n = std::min<std::size_t>(cur_.tailroom() - framing, data.size());
      if (chunked) {
        std::byte line[detail::max_chunk_line];
        append({line, detail::chunk_size_line(n, line)});
      }
      append(data.first(n));
      if (chunked)
        append(detail::crlf_bytes);
      data = data.subspan(n);
    }
    co_return true;
  }
  vtr::task<bool> write_lease(request& r, vtr::lease l) {
    co_return co_await write_borrowed(r, std::span<const std::byte>(l.bytes()));
  }
  // Bytes that fit are copied; more go out in place, behind what is buffered, as one
  // gather write (the buffered prefix, the chunk-size line, the bytes, CR LF).
  vtr::task<bool> write_borrowed(request& r, std::span<const std::byte> data) {
    if (!owner(r))
      co_return false;
    const std::size_t framing =
        content_length_ == unknown_length || body_ == detail::request_body::chunked
            ? detail::max_chunk_line + 2
            : 0;
    if (head_emitted_ && !cur_.empty() && data.size() + framing <= cur_.tailroom())
      co_return co_await write_copy(r, data);
    if (!admit(r, data.size()))
      co_return false;
    if (!co_await emit_head(false))
      co_return false;
    // The send role: no send in flight (and the reservation, if any, is the owner's).
    while (inflight_) {
      ++stats_->send_waits;
      const auto w = co_await changed();
      if (!w || broken_)
        co_return false;
    }
    if (broken_)
      co_return false;
    reserved_ = false; // consumed by this submission, if held
    vtr::lease prefix = std::move(cur_);
    vtr::lease g = pool_->try_acquire();
    if (g.empty() || !io::gather::begin(g)) {
      cur_ = std::move(prefix);
      retire(io::error::no_buffer_space);
      co_return false;
    }
    bool ok = prefix.empty() || prefix.size() == 0 || io::gather::add_borrowed(g, prefix.bytes());
    std::size_t added = 0;
    if (body_ == detail::request_body::chunked) {
      std::byte line[detail::max_chunk_line];
      const std::size_t n = detail::chunk_size_line(data.size(), line);
      ok = ok && io::gather::add_copy(g, std::span<const std::byte>(line, n));
      added += n + 2;
    }
    ok = ok && io::gather::add_borrowed(g, data);
    added += data.size();
    if (body_ == detail::request_body::chunked)
      ok = ok && io::gather::add_copy(g, detail::crlf_bytes);
    if (!ok) {
      retire(io::error::no_buffer_space);
      co_return false;
    }
    serialized_ += added;
    co_return co_await send(vtr::lease{}, std::move(g));
  }

  // Sends `l` (the writable buffer taken), or the gather table `g`: the one send in
  // flight. Advances submitted at once and completed as the stream confirms bytes.
  vtr::task<bool> send(vtr::lease l, vtr::lease g) {
    inflight_ = true;
    handoffs_ = 0;
    ++stats_->sends;
    submitted_ = serialized_;
    io::cancel_source src;
    typename Timers::deadline dl(*t_, src, t_->now() + cfg_->write_timeout);
    bool ok = true;
    io::error e = io::error::io_failure; // set by the failure that clears ok
    auto&& f = coroutine_frame_allocator();
    (void)f;
    while (ok && completed_ < submitted_) {
      // One clock reading per write attempt, for every request with bytes in it.
      if constexpr (timed)
        stamp(completed_, submitted_, &request_timing::first_send_started,
              &request_timing::last_send_started, now());
      std::size_t k = 0;
      io::result<std::size_t> st;
      if (!g.empty()) {
        if constexpr (io::gather_write_stream<Stream>) {
          auto c = co_await s_->write_gather(std::move(g), src.token(), io::write_option::flush);
          g = std::move(c.buffer);
          st = c.status;
          if (st)
            io::gather::advance(g, *st);
        } else {
          auto c = co_await io::write_all_gather(std::allocator_arg, f, *s_, std::move(g),
                                                 src.token(), io::write_option::flush);
          g = std::move(c.buffer);
          st = c.status;
        }
      } else if constexpr (io::owned_write_stream<Stream>) {
        // The stream takes the buffer and releases it when acknowledged.
        const std::size_t want = l.size();
        auto c = co_await s_->write_owned(std::move(l), src.token(), io::write_option::flush);
        l = std::move(c.buffer); // empty on success; on error the bytes come back
        st = c.status;
        if (st && *st != want) // the contract: all of it or an error
          st = std::unexpected(io::error::io_failure);
      } else {
        auto c = co_await s_->write(std::move(l), src.token(), io::write_option::flush);
        l = std::move(c.buffer);
        st = c.status;
        if (st && *st <= l.size())
          l.trim_front(static_cast<std::uint32_t>(*st));
      }
      if (!st || *st == 0) {
        e = st ? io::error::io_failure : st.error();
        if (e == io::error::canceled) {
          ++stats_->timeouts;
          e = io::error::timed_out;
        }
        ok = false;
        break;
      }
      k = *st;
      const std::uint64_t at_from = completed_;
      completed_ += k;
      if constexpr (timed) {
        stamp(at_from, completed_, &request_timing::first_send_completed,
              &request_timing::last_send_completed, now());
      }
    }
    inflight_ = false;
    if (!ok) {
      retire(e);
      co_return false;
    }
    notify();
    co_return true;
  }

  // Gets bytes up to position `p` submitted: sends the writable buffer, waiting while a
  // send is in flight or another coroutine holds the reservation. `mine`: the caller
  // holds the reservation, which this submission consumes. A completing send sends again
  // at once (up to send_rounds) for those waiting.
  vtr::task<bool> push(std::uint64_t p, bool mine) {
    for (;;) {
      if (broken_)
        co_return false;
      if (submitted_ >= p)
        co_return true;
      if (inflight_ || (reserved_ && !mine)) {
        ++stats_->send_waits;
        if (want_ < p)
          want_ = p;
        if (!co_await changed())
          co_return false;
        continue;
      }
      if (mine) {
        reserved_ = false;
        mine = false;
      }
      if (!co_await send(std::move(cur_), vtr::lease{}))
        co_return false;
      for (std::uint32_t round = 0; round < cfg_->send_rounds && !broken_ && !reserved_ &&
                                    want_ > submitted_ && !cur_.empty() && cur_.size() > 0;
           ++round)
        if (!co_await send(std::move(cur_), vtr::lease{}))
          co_return false;
    }
  }
  // For a coroutine that is not the writer: gets bytes up to `p` submitted, but while a
  // writer holds send ownership the batch is its to send (its finish sends or hands on,
  // and the last writer of a chain sends; one that goes away wakes this to look again),
  // so this waits rather than cut the batch short.
  vtr::task<bool> await_submitted(std::uint64_t p) {
    for (;;) {
      if (broken_)
        co_return false;
      if (submitted_ >= p)
        co_return true;
      if (!owned_)
        co_return co_await push(p, false);
      if (!co_await changed())
        co_return false;
    }
  }
  // Waits until bytes up to `p` have completed (sending them if needed).
  vtr::task<bool> complete_through(std::uint64_t p, bool mine) {
    if (!co_await push(p, mine))
      co_return false;
    while (completed_ < p) {
      if (broken_)
        co_return false;
      const auto w = co_await changed();
      if (!w)
        co_return false;
    }
    co_return true;
  }

  vtr::task<bool> flush(request& r) {
    if (!owner(r))
      co_return false;
    if (!co_await emit_head(false))
      co_return false;
    const bool mine = reserved_;
    co_return co_await complete_through(serialized_, mine);
  }
  vtr::task<bool> wait_for_flush_ready(request& r, io::cancel_token t) {
    for (;;) {
      if (!owner(r))
        co_return false;
      if (!inflight_ && !reserved_) {
        reserved_ = true;
        co_return true;
      }
      if (reserved_)
        co_return true; // already the owner's
      if (!co_await changed(t))
        co_return false; // canceled: nothing reserved
    }
  }
  vtr::task<bool> finish(request& r) {
    if (!owner(r))
      co_return false;
    slot& s = slots_[r.idx_];
    const bool chunked_or_none = content_length_ == unknown_length;
    if (s.early && !chunked_or_none && accepted_ != content_length_) {
      // The server answered early; the declared length cannot be met: the connection
      // closes once the response has been read.
      closing_ = true;
      end_message(s);
      co_return true;
    }
    if (content_length_ != unknown_length && accepted_ != content_length_) {
      if (!head_emitted_) {
        undo_begin();
        r.c_ = nullptr;
        co_return false; // nothing of it was written: as if never begun
      }
      retire(io::error::invalid_argument); // the server would wait for the rest
      co_return false;
    }
    if (!co_await emit_head(true))
      co_return false;
    if (body_ == detail::request_body::chunked) {
      if (!co_await ensure_room(sizeof detail::last_chunk_bytes))
        co_return false;
      append(detail::last_chunk_bytes);
    }
    const std::uint64_t end = serialized_;
    const bool mine = reserved_;
    const bool send_now = mine || cur_.size() >= cfg_->batch_target ||
                          handoffs_ >= cfg_->handoff_budget || writers_.empty() || !can_start();
    end_message(s);
    if (!send_now) {
      ++handoffs_;
      ++stats_->handoffs;
      co_return true; // the next writer appends; its finish (or a receive) sends both
    }
    co_return co_await push(end, mine);
  }
  // Publishes the message's end and passes ownership on.
  void end_message(slot& s) noexcept {
    s.end_pos = serialized_;
    s.stage = finished;
    stamp_one(s, &request_timing::last_byte_serialized);
    reserved_ = false;
    if (s.response_done && first_ == static_cast<std::uint32_t>(&s - slots_)) {
      free_head_slot(); // its (early) response was read while it was being written
      if (closing_ && count_ == 0)
        retire(io::error::closed);
    }
    release_ownership();
    notify();
  }
  vtr::task<bool> wait_for_sent(request& r) {
    if (!live(r) || slots_[r.idx_].stage != finished)
      co_return false;
    const std::uint64_t end = slots_[r.idx_].end_pos;
    if (!co_await await_submitted(end))
      co_return false;
    co_return co_await complete_through(end, false);
  }

  // A request goes away: drop what is left of it.
  void drop(std::uint32_t idx, std::uint32_t gen) noexcept {
    slot& s = slots_[idx];
    if (s.gen != gen || s.stage == free_slot)
      return;
    if constexpr (timed)
      s.handle.p = nullptr;
    if (broken_) {
      s.stage = free_slot;
      ++s.gen;
      return;
    }
    if (s.stage == writing && owned_ && wslot_ == idx) {
      if (!head_emitted_) {
        undo_begin(); // nothing of it written
        return;
      }
      retire(io::error::closed); // a message cut short cannot be completed
      return;
    }
    s.owner_gone = true;
    if (s.response_done) { // read to its end already (it is the head)
      if (first_ == idx) {
        free_head_slot();
        grant_next();
      }
    } else if (receiving_ && first_ == idx) {
      receiving_ = false; // the next receiver drains the rest
    }
    notify();
  }

  // --- receiving ---------------------------------------------------------------------------

  enum class head_result : std::uint8_t { final, continued, timed_out, failed };

  vtr::task<io::result<const response_head*>> receive(request& r) {
    if (!live(r) || slots_[r.idx_].taken)
      co_return std::unexpected(io::error::invalid_argument);
    {
      slot& s = slots_[r.idx_];
      if (s.stage == writing && !head_emitted_)
        co_return std::unexpected(io::error::invalid_argument);
      // Its bytes must be on their way before its response can come: its own (still
      // being written: an early response), or the batch's.
      const bool ok = s.stage == finished ? co_await await_submitted(s.end_pos)
                                          : co_await push(serialized_, false);
      if (!ok)
        co_return std::unexpected(err_);
    }
    for (;;) {
      if (broken_)
        co_return std::unexpected(err_);
      if (!receiving_) {
        if (first_ == r.idx_)
          break;
        if (slots_[first_].owner_gone) {
          co_await drain_head();
          continue;
        }
      }
      if (!co_await changed())
        co_return std::unexpected(io::error::canceled);
    }
    slot& s = slots_[r.idx_];
    receiving_ = true;
    s.taken = true;
    stamp_one(s, &request_timing::receive_acquired);
    if (head_ready_) {
      head_ready_ = false;
    } else if (rstate_ == rstate::none) {
      const auto h = co_await read_head(false, time::instant::max());
      if (h != head_result::final) {
        receiving_ = false;
        co_return std::unexpected(broken_ ? err_ : io::error::io_failure);
      }
    }
    // No body (HEAD, 204, 304, Content-Length: 0): the order moves on now; the head stays
    // valid until the caller next suspends.
    if (rstate_ == rstate::done)
      finish_response();
    co_return &head_;
  }

  vtr::task<io::result<std::span<const std::byte>>> read(request& r) {
    if (r.c_ != this)
      co_return std::unexpected(io::error::invalid_argument);
    if (broken_)
      co_return std::unexpected(err_);
    if (slots_[r.idx_].gen != r.gen_)
      co_return std::span<const std::byte>{}; // its response was read to its end
    if (!live(r) || !receiving_ || first_ != r.idx_ || !slots_[r.idx_].taken)
      co_return std::unexpected(io::error::invalid_argument);
    co_return co_await next_piece(time::instant::max());
  }

  // Reads the head slot's response head into head_. `until_continue`: return at a 100
  // (wait_continue). `cap`: an earlier deadline for each read (the continue wait's).
  vtr::task<head_result> read_head(bool until_continue, time::instant cap) {
    slot& s = slots_[first_];
    if (next_from_) {
      drop_front(next_from_);
      next_from_ = 0;
    }
    trailers_ = {};
    if (in_.empty()) {
      in_ = pool_->try_acquire();
      if (in_.empty()) {
        retire(io::error::no_buffer_space);
        co_return head_result::failed;
      }
    }
    response_started_ = t_->now();
    for (;;) {
      parser_.reset();
      head_.clear();
      for (;;) {
        if (in_.size() > 0)
          stamp_one(s, &request_timing::first_response_byte);
        const auto st =
            parser_.feed_unfolding({reinterpret_cast<char*>(in_.bytes().data()), in_.size()},
                                   cfg_->lim, s.head_request, head_);
        if (st == head_state::complete)
          break;
        if (st == head_state::failed) {
          ++stats_->bad_responses;
          retire(io::error::io_failure);
          co_return head_result::failed;
        }
        auto more = co_await read_more(cap);
        if (!more && more.error() == io::error::canceled && cap != time::instant::max() &&
            t_->now() >= cap && !broken_)
          co_return head_result::timed_out; // the continue wait ran out (bytes kept)
        if (!more || *more == 0) {
          if (more)
            ++stats_->bad_responses;
          retire(more ? io::error::connection_reset : more.error());
          co_return head_result::failed;
        }
      }
      const std::size_t hs = parser_.head_size();
      if (head_.interim() && head_.status != 101) {
        ++stats_->interim;
        drop_front(hs);
        if (until_continue && head_.status == 100)
          co_return head_result::continued;
        continue;
      }
      body_from_ = hs;
      break;
    }
    ++stats_->responses;
    if (head_.status == 101)
      head_.keep_alive = false; // the connection is no longer HTTP/1.1
    if (!head_.keep_alive)
      closing_ = true;
    if (!s.final_seen) {
      s.final_seen = true;
      if (!s.idempotent) {
        --unsafe_;
        notify(); // a writer waiting for this status may start
      }
    }
    if (s.stage == writing) {
      s.early = true;
      ++stats_->early_responses;
    }
    remaining_ = head_.content_length;
    dec_ = {};
    returned_ = chunk_consumed_ = 0;
    rstate_ = head_.body == response_framing::none ? rstate::done : rstate::body;
    if (rstate_ == rstate::done)
      next_from_ = body_from_;
    body_started_ = t_->now();
    co_return head_result::final;
  }

  // The next piece of the head slot's body; empty at its end, which releases the receive
  // order to the next request.
  vtr::task<io::result<std::span<const std::byte>>> next_piece(time::instant cap) {
    if (rstate_ == rstate::done) {
      finish_response();
      co_return std::span<const std::byte>{};
    }
    if (rstate_ != rstate::body || broken_)
      co_return std::unexpected(broken_ ? err_ : io::error::invalid_argument);
    drop_returned();
    for (;;) {
      const std::size_t avail = in_.size() - body_from_;
      switch (head_.body) {
      case response_framing::length:
        if (avail > 0) {
          const std::size_t n =
              static_cast<std::size_t>(std::min<std::uint64_t>(avail, remaining_));
          remaining_ -= n;
          returned_ = n;
          if (remaining_ == 0) {
            rstate_ = rstate::done;
            next_from_ = body_from_ + n;
            stamp_one(slots_[first_], &request_timing::last_response_byte, false);
          }
          co_return body_bytes(n);
        }
        break;
      case response_framing::until_close:
        if (avail > 0) {
          returned_ = avail;
          co_return body_bytes(avail);
        }
        break;
      case response_framing::chunked:
        if (avail > 0) {
          auto buf = std::span(reinterpret_cast<char*>(in_.bytes().data()) + body_from_, avail);
          const auto res = dec_.feed(buf, cfg_->lim);
          if (res.failed) {
            ++stats_->bad_responses;
            retire(io::error::io_failure);
            co_return std::unexpected(io::error::io_failure);
          }
          if (res.trailer_size) {
            if (trailers_.empty())
              trailers_ = pool_->try_acquire();
            if (trailers_.empty() || trailers_.tailroom() < res.trailer_size) {
              ++stats_->bad_responses;
              retire(io::error::message_too_long);
              co_return std::unexpected(io::error::message_too_long);
            }
            std::memcpy(trailers_.append(static_cast<std::uint32_t>(res.trailer_size)).data(),
                        buf.data() + res.trailer_from, res.trailer_size);
          }
          if (res.done) {
            parse_error err;
            const std::span<char> tr(reinterpret_cast<char*>(trailers_.bytes().data()),
                                     trailers_.empty() ? 0 : trailers_.size());
            if (!parse_response_trailers_unfolding(tr, cfg_->lim, head_, err)) {
              ++stats_->bad_responses;
              retire(io::error::io_failure);
              co_return std::unexpected(io::error::io_failure);
            }
            // The decoded bytes sit at body_from_; the next response starts after the
            // raw bytes consumed (the decoder moved data down within them).
            rstate_ = rstate::done;
            returned_ = 0;
            next_from_ = body_from_ + res.consumed;
            stamp_one(slots_[first_], &request_timing::last_response_byte, false);
            co_return body_bytes(res.produced);
          }
          chunk_consumed_ = res.consumed;
          returned_ = res.produced;
          if (res.produced > 0)
            co_return body_bytes(res.produced);
          drop_returned();
        }
        break;
      case response_framing::none:
        rstate_ = rstate::done;
        finish_response();
        co_return std::span<const std::byte>{};
      }
      auto more = co_await read_more(cap);
      if (!more) {
        retire(more.error());
        co_return std::unexpected(more.error());
      }
      if (*more == 0) {
        if (head_.body == response_framing::until_close) {
          closing_ = true;
          rstate_ = rstate::done;
          next_from_ = in_.size();
          stamp_one(slots_[first_], &request_timing::last_response_byte, false);
          finish_response();
          co_return std::span<const std::byte>{};
        }
        ++stats_->bad_responses;
        retire(io::error::connection_reset);
        co_return std::unexpected(io::error::connection_reset); // the body was cut short
      }
    }
  }

  // The head slot's response is read to its end: the receive order moves on.
  void finish_response() noexcept {
    slot& s = slots_[first_];
    stamp_one(s, &request_timing::receive_finished, false);
    s.response_done = true;
    rstate_ = rstate::none;
    receiving_ = false;
    if (s.stage != writing)
      free_head_slot(); // (one still being written is freed by its finish)
    if (closing_ && !broken_ && (count_ == 0 || s.stage != writing))
      retire(io::error::closed); // Connection: close, EOF or Upgrade: nothing more here
    grant_next();
    notify();
  }

  // Reads and drops the head slot's response (its request was destroyed), within
  // max_drain bytes and drain_timeout.
  vtr::task<void> drain_head() {
    // Its bytes may still be buffered (batched, then abandoned): they go out first. (The
    // caller may hold send ownership, in begin(): push, not await_submitted.)
    if (!co_await push(slots_[first_].end_pos, false))
      co_return;
    if (receiving_ || !slots_[first_].owner_gone)
      co_return; // someone else took it meanwhile
    receiving_ = true;
    const time::instant until = t_->now() + cfg_->drain_timeout;
    if (rstate_ == rstate::none && !head_ready_) {
      if (co_await read_head(false, until) != head_result::final) {
        if (!broken_)
          retire(io::error::timed_out);
        co_return;
      }
    }
    head_ready_ = false;
    std::uint64_t n = 0;
    for (;;) {
      auto p = co_await next_piece(until);
      if (!p) {
        if (!broken_)
          retire(p.error());
        co_return;
      }
      if (p->empty())
        break;
      n += p->size();
      if (n > cfg_->max_drain) {
        retire(io::error::message_too_long);
        co_return;
      }
    }
    ++stats_->drained;
  }

  vtr::task<io::result<continue_result>> wait_continue(request& r) {
    if (!owner(r) || !expect_)
      co_return std::unexpected(io::error::invalid_argument);
    if (!co_await emit_head(false))
      co_return std::unexpected(err_);
    if (!expect_) // a declared length of 0: no expectation was sent, nothing to wait for
      co_return continue_result::proceed;
    if (!co_await push(serialized_, reserved_)) // the head goes alone
      co_return std::unexpected(err_);
    const time::instant until = t_->now() + cfg_->continue_timeout;
    io::cancel_source src;
    typename Timers::deadline dl(*t_, src, until);
    // Earlier responses are read by their owners first.
    for (;;) {
      if (broken_)
        co_return std::unexpected(err_);
      if (!receiving_) {
        if (first_ == r.idx_)
          break;
        if (slots_[first_].owner_gone) {
          co_await drain_head();
          continue;
        }
      }
      if (!co_await changed(src.token())) {
        ++stats_->continue_timeouts;
        co_return continue_result::timed_out;
      }
    }
    if (head_ready_ || rstate_ != rstate::none)
      co_return continue_result::final_response; // already answered
    receiving_ = true;
    const head_result h = co_await read_head(true, until);
    receiving_ = false;
    notify();
    switch (h) {
    case head_result::continued:
      co_return continue_result::proceed;
    case head_result::timed_out:
      ++stats_->continue_timeouts;
      co_return continue_result::timed_out;
    case head_result::final:
      head_ready_ = true;
      co_return continue_result::final_response;
    case head_result::failed:
      break;
    }
    co_return std::unexpected(err_);
  }

  // The deadline of the next read: read_timeout, within the head's or the body's, and
  // within `cap`.
  [[nodiscard]] time::instant read_deadline(time::instant cap) const noexcept {
    const time::instant each = t_->now() + cfg_->read_timeout;
    const time::instant whole = rstate_ == rstate::body ? body_started_ + cfg_->body_timeout
                                                        : response_started_ + cfg_->head_timeout;
    time::instant d = whole < each ? whole : each;
    return cap < d ? cap : d;
  }
  vtr::task<io::result<std::size_t>> read_more(time::instant cap) {
    if (in_.tailroom() == 0) {
      ++stats_->bad_responses;
      co_return std::unexpected(io::error::message_too_long);
    }
    io::cancel_source src;
    typename Timers::deadline dl(*t_, src, read_deadline(cap));
    auto c = co_await s_->read(std::move(in_), src.token());
    in_ = std::move(c.buffer);
    if (!c.status) {
      if (c.status.error() == io::error::canceled && t_->now() < cap)
        ++stats_->timeouts;
      co_return std::unexpected(c.status.error());
    }
    co_return *c.status;
  }
  std::span<const std::byte> body_bytes(std::size_t n) const noexcept {
    return in_.bytes().subspan(body_from_, n);
  }
  void drop_front(std::size_t n) noexcept {
    const std::size_t rest = in_.size() - n;
    if (rest)
      std::memmove(in_.bytes().data(), in_.bytes().data() + n, rest);
    in_.trim_back(static_cast<std::uint32_t>(n));
  }
  void drop_returned() noexcept {
    const std::size_t n = head_.body == response_framing::chunked ? chunk_consumed_ : returned_;
    if (n == 0)
      return;
    const std::size_t rest = in_.size() - body_from_ - n;
    std::byte* base = in_.bytes().data() + body_from_;
    if (rest)
      std::memmove(base, base + n, rest);
    in_.trim_back(static_cast<std::uint32_t>(n));
    returned_ = chunk_consumed_ = 0;
  }

  Stream* s_;
  Timers* t_;
  buffer_pool* pool_;
  const pipeline_config* cfg_;
  pipeline_stats* stats_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  [[no_unique_address]] detail::clock_holder<Clock> clock_{};
  Waits writers_;  // waiting for send ownership
  Waits progress_; // waiting for any change
  slot slots_[MaxOutstanding]{};
  std::uint32_t first_ = 0, count_ = 0; // the ring of requests in flight: the receive order
  std::uint32_t unsafe_ = 0;            // non-idempotent requests without a final status
  std::uint32_t handoffs_ = 0;          // since the last send
  std::uint64_t serialized_ = 0, submitted_ = 0, completed_ = 0, want_ = 0;
  bool owned_ = false, reserved_ = false, inflight_ = false, receiving_ = false, broken_ = false,
       closing_ = false, head_ready_ = false;
  io::error err_ = io::error::closed;
  vtr::lease cur_; // the writable buffer
  // The message being written (one owner at a time).
  std::uint32_t wslot_ = 0;
  std::string_view method_, target_, host_;
  prepared_view prepared_{};
  field fields_[max_fields]{};
  unsigned field_count_ = 0;
  std::uint64_t content_length_ = unknown_length, accepted_ = 0;
  detail::request_body body_ = detail::request_body::none;
  bool head_emitted_ = false, expect_ = false;
  // The response being read (the head slot's).
  rstate rstate_ = rstate::none;
  vtr::lease in_, trailers_;
  response_parser parser_;
  response_head head_;
  chunked_decoder dec_;
  std::size_t body_from_ = 0, returned_ = 0, chunk_consumed_ = 0, next_from_ = 0;
  std::uint64_t remaining_ = 0;
  time::instant response_started_{}, body_started_{};
};

} // namespace vtr::http
