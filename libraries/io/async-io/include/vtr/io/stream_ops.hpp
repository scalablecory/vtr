// The operations of a stream under decision 0054 (stream.hpp), for implementers: the
// state an operation shares with its stream (`lent_write`, `lease_read`) and the awaiters
// that keep the contract's rules once for every implementation.
//
// An awaiter issues its operation in its constructor (a write takes its place in the
// stream's order at the call) and is neither copied nor moved: the stream links the
// object itself. It is returned as a prvalue, so it is built where the caller keeps it.
//
// The stream's policy `Ops` for each operation:
//   using stream_type;                                   // the state the op is issued on
//   static void issue(stream_type&, lent_write& or lease_read&);  // queue it, or end it now
//   static void cancel(stream_type&, the op&) noexcept;  // end it early, or leave it
// Neither may resume a coroutine: issue runs inside the caller's call and cancel inside
// request_cancel(). A stream ends an operation with its `end`/`deliver`, which return the
// coroutine to resume (null when the operation was not awaited yet); it resumes that
// coroutine itself, from its own event (a completion it delivers, never from issue or
// cancel), at once or later. Until then the operation still counts as outstanding for the
// abandon check.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>

namespace vtr::io {

// What every stream operation shares with its stream: whether it is still pending, its
// end code, and the coroutine awaiting it.
class stream_op {
public:
  stream_op(const stream_op&) = delete;
  stream_op& operator=(const stream_op&) = delete;

  // Whether the stream has not ended the operation yet.
  [[nodiscard]] bool pending() const noexcept { return pending_; }
  [[nodiscard]] cancel_token token() const noexcept { return token_; }

  // For the stream: ends the operation with `code` (errc{} for success). Returns the
  // coroutine to resume, or null when the operation was not awaited yet.
  [[nodiscard]] std::coroutine_handle<> end(error code) noexcept {
    VTR_ASSERT(pending_);
    pending_ = false;
    code_ = code;
    return waiter_;
  }

protected:
  explicit stream_op(cancel_token token) noexcept : token_(token) {}
  ~stream_op() = default;

  // Panics when the operation is outstanding: pending, or ended with its coroutine not yet
  // resumed (the contract's abandon rule).
  void check_not_abandoned() const noexcept {
    if (pending_ || waiter_)
      vtr::panic("io: a stream operation was abandoned while outstanding (cancel it, then "
                 "await it)");
  }
  // await_resume's common part: the code, after the awaiting coroutine resumed.
  [[nodiscard]] error resumed() noexcept {
    VTR_ASSERT(!pending_);
    waiter_ = {};
    return code_;
  }

  std::coroutine_handle<> waiter_{}; // set by await_suspend, cleared by await_resume
  cancel_token token_;               // the caller's
  error code_{};                     // the end code; errc{} for success
  bool pending_ = true;              // until the stream ends the operation
};

// A write as its stream sees it: the lent bytes, the option, and how far the stream got.
// Linked into the stream's list of pending writes (write_list) while pending.
class lent_write : public list_hook, public stream_op {
public:
  [[nodiscard]] std::span<const std::byte> bytes() const noexcept { return bytes_; }
  [[nodiscard]] write_option option() const noexcept { return option_; }

  // For the stream: the bytes it has taken so far (0 until it starts the write).
  std::size_t taken = 0;
  // For the stream: one word of its own per write (the simulator: when it may arrive).
  std::uint64_t stream_word = 0;

protected:
  lent_write(std::span<const std::byte> bytes, write_option option, cancel_token token) noexcept
      : stream_op(token), bytes_(bytes), option_(option) {}
  ~lent_write() = default;

private:
  std::span<const std::byte> bytes_;
  write_option option_;
};

// A stream's pending writes, in the order issued.
using write_list = intrusive_list<lent_write>;

// A read as its stream sees it: where the received lease goes.
class lease_read : public stream_op {
public:
  // For the stream: ends the read with `buffer` (empty: the end of the stream). Returns the
  // coroutine to resume, or null.
  [[nodiscard]] std::coroutine_handle<> deliver(vtr::lease buffer) noexcept {
    buffer_ = std::move(buffer);
    return end(error{});
  }

protected:
  explicit lease_read(cancel_token token) noexcept : stream_op(token) {}
  ~lease_read() = default;

  vtr::lease buffer_; // the delivered buffer, until await_resume hands it over
};

namespace detail {
// The cancel registration of an awaiter, which finds its operation again.
template <class Op>
struct op_cancel : cancel_registration {
  Op* op = nullptr;
};

// Throws what an operation's end code says (stream.hpp): nothing for success or a value.
inline void raise_stream_failure(error code) {
  if (code != error{} && !is_outcome(code))
    raise_failure(code);
}
} // namespace detail

// The awaiter of a write on a stream whose policy is `Ops` (the header comment).
template <class Ops>
class write_awaiter final : public lent_write {
public:
  using stream_type = typename Ops::stream_type;

  // Issues the write. Throws: what Ops::issue throws (std::bad_alloc), with nothing issued.
  write_awaiter(stream_type& owner, std::span<const std::byte> bytes, write_option option,
                cancel_token token)
      : lent_write(bytes, option, token), stream_(&owner) {
    cancel_.op = this;
    Ops::issue(owner, *this);
    if (pending() && !token.register_callback(cancel_, &on_cancel) && token.requested())
      Ops::cancel(owner, *this);
  }
  write_awaiter(const write_awaiter&) = delete;
  write_awaiter& operator=(const write_awaiter&) = delete;
  ~write_awaiter() {
    cancel_.unregister();
    check_not_abandoned();
  }

  bool await_ready() const noexcept { return !pending(); }
  void await_suspend(std::coroutine_handle<> awaiting) noexcept { waiter_ = awaiting; }
  // Throws: stream.hpp's failures for a write.
  outcome<void> await_resume() {
    cancel_.unregister();
    const error code = resumed();
    detail::raise_stream_failure(code);
    if (code != error{})
      return std::unexpected(code);
    return {};
  }

private:
  static void on_cancel(cancel_registration* r) noexcept {
    auto* self = static_cast<write_awaiter*>(static_cast<detail::op_cancel<lent_write>*>(r)->op);
    if (self->pending())
      Ops::cancel(*self->stream_, *self);
  }

  stream_type* stream_;                  // the stream it was issued on
  detail::op_cancel<lent_write> cancel_; // registered with the token while pending
};

// The awaiter of a read on a stream whose policy is `Ops` (the header comment).
template <class Ops>
class read_awaiter final : public lease_read {
public:
  using stream_type = typename Ops::stream_type;

  // Issues the read. Panics when another read is outstanding (Ops::issue checks).
  read_awaiter(stream_type& owner, cancel_token token) : lease_read(token), stream_(&owner) {
    cancel_.op = this;
    Ops::issue(owner, *this);
    if (pending() && !token.register_callback(cancel_, &on_cancel) && token.requested())
      Ops::cancel(owner, *this);
  }
  read_awaiter(const read_awaiter&) = delete;
  read_awaiter& operator=(const read_awaiter&) = delete;
  ~read_awaiter() {
    cancel_.unregister();
    check_not_abandoned();
  }

  bool await_ready() const noexcept { return !pending(); }
  void await_suspend(std::coroutine_handle<> awaiting) noexcept { waiter_ = awaiting; }
  // Throws: stream.hpp's failures for a read; the delivered lease (none) goes back first.
  outcome<vtr::lease> await_resume() {
    cancel_.unregister();
    const error code = resumed();
    detail::raise_stream_failure(code);
    if (code != error{})
      return std::unexpected(code);
    return std::move(buffer_);
  }

private:
  static void on_cancel(cancel_registration* r) noexcept {
    auto* self = static_cast<read_awaiter*>(static_cast<detail::op_cancel<lease_read>*>(r)->op);
    if (self->pending())
      Ops::cancel(*self->stream_, *self);
  }

  stream_type* stream_;                  // the stream it was issued on
  detail::op_cancel<lease_read> cancel_; // registered with the token while pending
};

} // namespace vtr::io
