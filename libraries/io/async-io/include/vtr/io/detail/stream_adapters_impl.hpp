// The awaiters and bodies of stream_adapters.hpp's adapters.
#pragma once

#include <algorithm>
#include <vtr/io/stream_adapters.hpp>

namespace vtr::io {

namespace detail {
// A lease-width cursor over one logical borrowed write, including its final option.
struct borrowed_write_cursor {
  std::size_t remaining;                    // logical bytes not yet accepted
  std::size_t sent = 0;                     // logical bytes accepted, across all chunks
  std::uint32_t limit = UINT32_MAX;         // maximum lease-width submission
  write_option option = write_option::none; // applies only to the final logical bytes

  [[nodiscard]] std::uint32_t size() const noexcept {
    return static_cast<std::uint32_t>(std::min(remaining, std::size_t(limit)));
  }
  [[nodiscard]] write_option next_option() const noexcept {
    return remaining <= limit ? option : write_option::none;
  }
  // Called after terminal acceptance of at most the current submission.
  void advance(std::size_t count) noexcept {
    VTR_ASSERT(count <= size());
    remaining -= count;
    sent += count;
  }
};
} // namespace detail

// ---------------------------------------------------------------------------------------
// byte_stream_as_stream

// One read of B into a buffer from the source, issued when the awaiter is made (B's read
// itself starts when it is awaited, as B's operations do).
template <byte_stream B, buffer_source P>
class byte_stream_as_stream<B, P>::read_awaiter {
  using inner_type = decltype(std::declval<B&>().read(vtr::lease{}, cancel_token{}));

public:
  read_awaiter(byte_stream_as_stream& s, cancel_token token)
      : stream_(&s), inner_(s.inner_.read(claim(s, starved_), token)) {}
  read_awaiter(const read_awaiter&) = delete;
  read_awaiter& operator=(const read_awaiter&) = delete;
  ~read_awaiter() {
    if (suspended_ || (issued_ && !starved_ && !inner_.await_ready()))
      vtr::panic("io: a stream operation was abandoned while outstanding (cancel it, then "
                 "await it)");
    if (issued_)
      stream_->reading_ = false;
  }

  bool await_ready() { return starved_ || inner_.await_ready(); }
  decltype(auto) await_suspend(std::coroutine_handle<> h) {
    suspended_ = true;
    return inner_.await_suspend(h);
  }
  // Throws: what B's read throws (its buffer released).
  outcome<vtr::lease> await_resume() {
    suspended_ = false;
    issued_ = false;
    stream_->reading_ = false;
    if (starved_)
      return std::unexpected(error::no_buffer_space);
    completion<std::size_t> done = inner_.await_resume();
    if (!done.status)
      return std::unexpected(done.status.error());
    if (*done.status == 0)
      return vtr::lease{}; // the end of the stream; the buffer goes back
    return std::move(done.buffer);
  }

private:
  // Marks the read outstanding and takes its buffer (`starved` when the source is empty).
  static vtr::lease claim(byte_stream_as_stream& s, bool& starved) {
    if (s.reading_)
      vtr::panic("io::byte_stream_as_stream: a read was issued while another is outstanding");
    s.reading_ = true;
    vtr::lease buffer = s.source_->try_acquire(0);
    starved = buffer.empty();
    return buffer;
  }

  byte_stream_as_stream* stream_;
  bool starved_ = false;   // the source was empty: B's read is never awaited
  bool issued_ = true;     // this read holds the stream's reading_ flag
  bool suspended_ = false; // awaited and not resumed yet
  inner_type inner_;       // B's read (declared last: claim() sets starved_ first)
};

// A write, queued in the adapter's order and sent by pump().
template <byte_stream B, buffer_source P>
class byte_stream_as_stream<B, P>::write_awaiter final : public lent_write {
public:
  write_awaiter(byte_stream_as_stream& s, std::span<const std::byte> bytes, write_option option,
                cancel_token token)
      : lent_write(bytes, option, token) {
    s.issue(*this);
  }
  write_awaiter(const write_awaiter&) = delete;
  write_awaiter& operator=(const write_awaiter&) = delete;
  ~write_awaiter() { check_not_abandoned(); }

  bool await_ready() const noexcept { return !pending(); }
  void await_suspend(std::coroutine_handle<> h) noexcept { waiter_ = h; }
  // Throws: what B's write threw, as its code's kind; connection_failure
  // (connection_aborted) behind a write canceled partway; state_conflict (closed) after
  // close().
  outcome<void> await_resume() {
    const error code = resumed();
    detail::raise_stream_failure(code);
    if (code != error{})
      return std::unexpected(code);
    return {};
  }
};

template <byte_stream B, buffer_source P>
void byte_stream_as_stream<B, P>::issue(lent_write& op) {
  if (closed_) {
    (void)op.end(error::closed);
    return;
  }
  if (broken_) {
    (void)op.end(error::connection_aborted);
    return;
  }
  if (pumping_) {
    writes_.push_back(op);
    return;
  }
  vtr::task<void> run = pump(this); // default frame allocation panics on exhaustion
  writes_.push_back(op);
  pumping_ = true;
  vtr::start_detached(std::move(run), nullptr, "io::byte_stream_as_stream write pump");
}

// Sends the queued writes in order, one at a time through B's writes, and ends each. It
// resumes a write's coroutine itself; the last one only as its final action, since that
// coroutine may destroy the adapter once nothing is outstanding.
template <byte_stream B, buffer_source P>
vtr::task<void> byte_stream_as_stream<B, P>::pump(byte_stream_as_stream* self) {
  for (;;) {
    lent_write& op = self->writes_.front();
    const std::span<const std::byte> bytes = op.bytes();
    error code{};
    detail::borrowed_write_cursor cursor{.remaining = bytes.size(), .option = op.option()};
    if (self->closed_)
      code = error::closed;
    else if (self->broken_)
      code = error::connection_aborted;
    else if (op.token().requested())
      code = error::canceled;
    else if (!bytes.empty() || op.option() != write_option::none) {
      do {
        const auto region = bytes.subspan(cursor.sent, cursor.size());
        vtr::lease lent =
            vtr::lease::borrow({const_cast<std::byte*>(region.data()), region.size()});
        lent.commit(lent.capacity()); // the active region is the bytes
        error failed{};
        completion<std::size_t> done{std::unexpected(error::io_failure), {}};
        try {
          done = co_await self->inner_.write(std::move(lent), op.token(), cursor.next_option());
        } catch (const vtr::failure& e) {
          failed = e.code();
        }
        if (failed != error{}) {
          code = failed;
          break;
        }
        if (!done.status) {
          code = done.status.error();
          break;
        }
        if (*done.status == 0 && !bytes.empty()) {
          code = error::io_failure; // B took nothing and did not fail: it cannot go on
          break;
        }
        cursor.advance(*done.status);
      } while (cursor.remaining != 0);
    }
    if (code != error{} && cursor.sent != 0)
      self->broken_ = true; // part of it left: what follows would not join it
    write_list::erase(op);
    const std::coroutine_handle<> h = op.end(code);
    if (self->writes_.empty()) {
      self->pumping_ = false;
      if (h)
        h.resume();
      co_return;
    }
    if (h)
      h.resume(); // writes are outstanding, so the adapter outlives this
  }
}

// ---------------------------------------------------------------------------------------
// stream_as_byte_stream

// Stable ownership shared by the presentation, native awaiters and shutdown driver.
template <stream S>
struct stream_as_byte_stream<S>::state : vtr::detached_hook {
  explicit state(S native) : inner(std::move(native)) {
    on_failure = [](vtr::detached_hook* hook, std::exception_ptr exception) noexcept {
      static_cast<state*>(hook)->failure = std::move(exception);
    };
    on_done = [](vtr::detached_hook* hook) noexcept { release(static_cast<state*>(hook)); };
  }
  S inner;
  vtr::lease leftover;        // successful reads retained across slices and shutdown failures
  std::exception_ptr failure; // unobserved shutdown exception, consumed once on this core
  std::size_t references = 1; // presentation plus native awaiters and shutdown driver
  error shutdown_error{};     // unobserved shutdown value result
  bool closed = false;
  bool shut = false;
};

template <stream S>
stream_as_byte_stream<S>::stream_as_byte_stream(S inner) : state_(new state(std::move(inner))) {}

template <stream S>
stream_as_byte_stream<S>&
stream_as_byte_stream<S>::operator=(stream_as_byte_stream&& other) noexcept {
  if (this != &other) {
    state* previous = std::exchange(state_, std::exchange(other.state_, nullptr));
    if (previous != nullptr && !previous->closed) {
      previous->closed = true;
      previous->leftover.reset();
      previous->inner.close();
    }
    release(previous);
  }
  return *this;
}

template <stream S>
stream_as_byte_stream<S>::state_ref::state_ref(state* shared) : value(shared) {
  VTR_ASSERT(shared != nullptr);
  ++shared->references;
}

template <stream S>
stream_as_byte_stream<S>::state_ref::~state_ref() {
  release(value);
}

template <stream S>
void stream_as_byte_stream<S>::release(state* value) noexcept {
  if (value != nullptr && --value->references == 0)
    delete value;
}

template <stream S>
S& stream_as_byte_stream<S>::inner() noexcept {
  VTR_ASSERT(state_ != nullptr);
  return state_->inner;
}

template <stream S>
error stream_as_byte_stream<S>::observe_shutdown(state* value) {
  if (value->failure)
    std::rethrow_exception(std::exchange(value->failure, nullptr));
  return std::exchange(value->shutdown_error, error{});
}

// A read into the caller's lease: from what the last read of S left, else from one read of
// S, issued when the awaiter is made.
template <stream S>
class stream_as_byte_stream<S>::read_awaiter {
public:
  read_awaiter(stream_as_byte_stream& s, vtr::lease buffer, cancel_token token)
      : owner_(s.state_), buffer_(std::move(buffer)) {
    state& shared = *owner_.value;
    if (shared.closed) {
      early_ = error::closed;
    } else if (buffer_.spare().empty()) {
      early_ = error::invalid_argument; // decision 0096 R10: nowhere to read into
    } else if (shared.failure || shared.shutdown_error != error{}) {
      failure_ = std::exchange(shared.failure, nullptr);
      shutdown_error_ = std::exchange(shared.shutdown_error, error{});
    } else if (shared.leftover.empty()) {
      ::new (static_cast<void*>(&inner_)) inner_read(shared.inner.read(token));
      engaged_ = true;
    }
  }
  read_awaiter(const read_awaiter&) = delete;
  read_awaiter& operator=(const read_awaiter&) = delete;
  ~read_awaiter() {
    if (engaged_)
      inner_.~inner_read();
  }

  bool await_ready() { return !engaged_ || inner_.await_ready(); }
  decltype(auto) await_suspend(std::coroutine_handle<> h) { return inner_.await_suspend(h); }
  // Throws: state_conflict (closed) after close(); invalid_argument for a lease with no
  // spare room; what S's read or the shutdown write throws. Successful native read bytes
  // stay in leftover when observing shutdown failure. The caller's lease is released first.
  completion<std::size_t> await_resume() {
    if (early_ != error{}) {
      buffer_.reset();
      raise_failure(early_);
    }
    if (failure_)
      std::rethrow_exception(std::exchange(failure_, nullptr));
    if (shutdown_error_ != error{})
      return {std::unexpected(shutdown_error_), std::move(buffer_)};
    if (engaged_) {
      outcome<vtr::lease> got = inner_.await_resume();
      if (!got)
        return {std::unexpected(got.error()), std::move(buffer_)};
      if (got->empty())
        return {std::size_t{0}, std::move(buffer_)}; // the end of the stream
      owner_.value->leftover = std::move(*got);
    }
    const error shutdown_error = owner_.value->closed ? error{} : observe_shutdown(owner_.value);
    if (shutdown_error != error{})
      return {std::unexpected(shutdown_error), std::move(buffer_)};
    vtr::lease& from = owner_.value->leftover;
    const std::uint32_t n = std::min(from.size(), buffer_.tailroom());
    std::memcpy(buffer_.spare().data(), from.bytes().data(), n);
    buffer_.commit(n);
    from.trim_front(n);
    if (from.size() == 0)
      from.reset();
    return {std::size_t{n}, std::move(buffer_)};
  }

private:
  state_ref owner_;   // destroyed after the native awaiter and caller's buffer
  vtr::lease buffer_; // the caller's, returned with the completion
  union {
    inner_read inner_; // S's read, while engaged_
  };
  bool engaged_ = false;       // inner_ holds a read
  std::exception_ptr failure_; // shutdown failure claimed before native issue
  error shutdown_error_{};     // shutdown value claimed before native issue
  error early_{};              // a failure found before any read was issued
};

// A write of the caller's lease, lent to one write of S; the lease comes back whole.
template <stream S>
class stream_as_byte_stream<S>::write_awaiter {
public:
  write_awaiter(stream_as_byte_stream& s, vtr::lease buffer, cancel_token token,
                write_option option)
      : owner_(s.state_), buffer_(std::move(buffer)) {
    if (owner_.value->closed) {
      early_ = error::closed;
    } else if (!owner_.value->failure && owner_.value->shutdown_error == error{}) {
      ::new (static_cast<void*>(&inner_))
          inner_write(owner_.value->inner.write(buffer_.bytes(), option, token));
      engaged_ = true;
    } else {
      failure_ = std::exchange(owner_.value->failure, nullptr);
      shutdown_error_ = std::exchange(owner_.value->shutdown_error, error{});
    }
  }
  write_awaiter(const write_awaiter&) = delete;
  write_awaiter& operator=(const write_awaiter&) = delete;
  ~write_awaiter() {
    if (engaged_)
      inner_.~inner_write();
  }

  bool await_ready() { return !engaged_ || inner_.await_ready(); }
  decltype(auto) await_suspend(std::coroutine_handle<> h) { return inner_.await_suspend(h); }
  // Throws: what S's write or the shutdown write throws; the caller's lease is released first.
  completion<std::size_t> await_resume() {
    if (early_ != error{}) {
      buffer_.reset();
      raise_failure(early_);
    }
    if (failure_)
      std::rethrow_exception(std::exchange(failure_, nullptr));
    if (shutdown_error_ != error{})
      return {std::unexpected(shutdown_error_), std::move(buffer_)};
    if (engaged_) {
      outcome<void> done = inner_.await_resume();
      if (!done)
        return {std::unexpected(done.error()), std::move(buffer_)};
    }
    const error shutdown_error = owner_.value->closed ? error{} : observe_shutdown(owner_.value);
    if (shutdown_error != error{})
      return {std::unexpected(shutdown_error), std::move(buffer_)};
    return {std::size_t{buffer_.size()}, std::move(buffer_)};
  }

private:
  state_ref owner_;   // native awaiter is destroyed before the final state reference
  vtr::lease buffer_; // the caller's: lent to S until S's write completes
  union {
    inner_write inner_; // S's write (declared after buffer_, whose bytes it borrows)
  };
  bool engaged_ = false;
  std::exception_ptr failure_; // shutdown failure claimed before native issue
  error shutdown_error_{};     // shutdown value claimed before native issue
  error early_{}; // close found before native issue takes precedence over shutdown failure
};

template <stream S>
void stream_as_byte_stream<S>::shutdown_write() {
  VTR_ASSERT(state_ != nullptr);
  if (state_->closed)
    vtr::raise<vtr::state_conflict>(error::closed);
  (void)observe_shutdown(state_);
  if (state_->shut)
    return;
  vtr::task<void> run = shutdown(state_);
  state_->shut = true;
  ++state_->references;
  vtr::start_detached(std::move(run), state_, "io::stream_as_byte_stream shutdown");
}

template <stream S>
vtr::task<void> stream_as_byte_stream<S>::shutdown(state* value) {
  outcome<void> done =
      co_await value->inner.write({}, write_option::flush_and_shutdown_write, cancel_token{});
  if (!done)
    value->shutdown_error = done.error();
}

template <stream S>
void stream_as_byte_stream<S>::close() noexcept {
  if (state_ == nullptr || state_->closed)
    return;
  state_->closed = true;
  state_->leftover.reset();
  state_->inner.close();
}

template <stream S>
void stream_as_byte_stream<S>::abort() noexcept
  requires abortable<S>
{
  if (state_ == nullptr || state_->closed)
    return;
  state_->closed = true;
  state_->leftover.reset();
  state_->inner.abort();
}

} // namespace vtr::io
