// What http::client reads and writes under a web::client: the connection, plain or secure, and
// the time, which ends when the program says stop.
#pragma once

#include <coroutine>
#include <cstddef>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/secure_stream.hpp>

namespace vtr::web::detail {

// The loop's time, for a client that knows deadlines and no token: a deadline is also there as
// soon as `stop` is.
class stoppable_time {
public:
  explicit stoppable_time(exec::executor& loop) noexcept : loop_(&loop) {}
  [[nodiscard]] time::instant now() const noexcept { return loop_->now(); }
  auto sleep_until(time::instant at, io::cancel_token token) noexcept {
    return loop_->sleep_until(at, token);
  }

  // Asks `source` to stop at `at`, or when the token of the call says so.
  class deadline : io::cancel_registration {
  public:
    deadline(stoppable_time& time, io::cancel_source& source, time::instant at) noexcept
        : limit_(*time.loop_, source, at), source_(&source) {
      if (time.stop.requested())
        source.request_cancel();
      else
        time.stop.register_callback(*this, &stopped);
    }

  private:
    static void stopped(io::cancel_registration* one) noexcept {
      static_cast<deadline*>(one)->source_->request_cancel();
    }
    exec::executor::deadline limit_;
    io::cancel_source* source_;
  };

  io::cancel_token stop; // of the call that is under way

private:
  exec::executor* loop_;
};

// What a wire saw.
struct wire_marks {
  bool heard = false;          // a byte of the server came
  std::optional<errc> failure; // how the last read or write failed, if one did
};

// A read or write of one of two streams, chosen when it is made.
template <class Plain, class Secure>
class wire_op {
public:
  // `plain()` or `secure()` returns the operation, which is built in place.
  template <class MakePlain, class MakeSecure>
  wire_op(wire_marks& marks, bool is_secure, bool reads, MakePlain plain, MakeSecure secure)
      : marks_(&marks), is_secure_(is_secure), reads_(reads) {
    if (is_secure)
      ::new (&secure_) Secure(secure());
    else
      ::new (&plain_) Plain(plain());
  }
  wire_op(const wire_op&) = delete;
  wire_op& operator=(const wire_op&) = delete;
  ~wire_op() {
    if (is_secure_)
      secure_.~Secure();
    else
      plain_.~Plain();
  }

  bool await_ready() noexcept { return is_secure_ ? secure_.await_ready() : plain_.await_ready(); }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> waiter) noexcept {
    return is_secure_ ? suspend(secure_, waiter) : suspend(plain_, waiter);
  }
  io::completion<std::size_t> await_resume() {
    auto done = is_secure_ ? secure_.await_resume() : plain_.await_resume();
    if (!done.status)
      marks_->failure = done.status.error();
    else if (reads_ && *done.status != 0)
      marks_->heard = true;
    return done;
  }

private:
  // The three forms of await_suspend as the one that says whom to go on with.
  template <class Op>
  static std::coroutine_handle<> suspend(Op& op, std::coroutine_handle<> waiter) noexcept {
    using form = decltype(op.await_suspend(waiter));
    if constexpr (std::is_void_v<form>) {
      op.await_suspend(waiter);
      return std::noop_coroutine();
    } else if constexpr (std::is_same_v<form, bool>) {
      const bool waits = op.await_suspend(waiter);
      return waits ? std::coroutine_handle<>(std::noop_coroutine()) : waiter;
    } else {
      return op.await_suspend(waiter);
    }
  }

  wire_marks* marks_;
  const bool is_secure_, reads_;
  union {
    Plain plain_;
    Secure secure_;
  };
};

// The connection to one server: none yet, a plain one, or with `WithTls` a secure one. An
// io::byte_stream in the form that http takes, whose failures are values.
template <io::converted_stream Plain, bool WithTls>
class wire {
  struct never {}; // stands for the secure stream of a client that has none
  using secure_type = std::conditional_t<WithTls, std::optional<tls::secure_stream<Plain>>, never>;

public:
  void open(Plain made) {
    marks = {};
    plain_.emplace(std::move(made));
  }
  void open(tls::secure_stream<Plain> made)
    requires WithTls
  {
    marks = {};
    secure_.emplace(std::move(made));
  }
  [[nodiscard]] bool is_open() const noexcept { return plain_.has_value() || is_secure(); }
  [[nodiscard]] bool is_secure() const noexcept {
    if constexpr (WithTls)
      return secure_.has_value();
    else
      return false;
  }
  // The plain connection, for the next request; none is open after it.
  [[nodiscard]] Plain take_plain() noexcept {
    Plain out = std::move(*plain_);
    plain_.reset();
    return out;
  }
  void close() noexcept {
    plain_.reset();
    if constexpr (WithTls)
      secure_.reset();
  }
  // Hangs up after a whole answer: a secure connection says goodbye first.
  void say_goodbye() noexcept {
    if constexpr (WithTls) {
      if (secure_) {
        try {
          secure_->shutdown_write();
        } catch (const failure&) { // it is gone already
          marks.failure = errc::closed;
        }
      }
    }
    close();
  }

  auto read(vtr::lease buffer, io::cancel_token token = {}) {
    return make(true, [&](auto& stream) { return stream.read(std::move(buffer), token); });
  }
  auto write(vtr::lease buffer, io::cancel_token token = {},
             io::write_option option = io::write_option::none) {
    return make(false,
                [&](auto& stream) { return stream.write(std::move(buffer), token, option); });
  }
  io::result<void> shutdown_write() noexcept {
    return std::unexpected(io::error::invalid_argument); // http/1.1 never half closes
  }

  wire_marks marks;

private:
  template <class Call>
  auto make(bool reads, Call call) {
    const auto plain = [&] { return io::make_legacy_op([&] { return call(*plain_); }); };
    using plain_op = decltype(plain());
    if constexpr (WithTls) {
      const auto secure = [&] { return io::make_legacy_op([&] { return call(*secure_); }); };
      return wire_op<plain_op, decltype(secure())>(marks, is_secure(), reads, plain, secure);
    } else {
      return wire_op<plain_op, plain_op>(marks, false, reads, plain, plain);
    }
  }

  std::optional<Plain> plain_;
  [[no_unique_address]] secure_type secure_;
};

} // namespace vtr::web::detail
