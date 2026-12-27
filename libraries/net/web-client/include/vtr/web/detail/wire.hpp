// What http::client reads and writes under a web::client: the connection, plain or secure, and
// the time, which ends when the program says stop.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <limits>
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
  // The latest moment at which the server surely still had something to say: its bytes came then.
  // Bytes for which a read did not have to wait may have lain here since the read before.
  time::instant spoke{};
  time::instant asked{}; // when the read that is under way began
};

// A read or write of one of two streams, chosen when it is made.
template <class Plain, class Secure>
class wire_op {
public:
  // `plain()` or `secure()` returns the operation, which is built in place. `read_on` is the
  // loop of a read, and null for a write.
  template <class MakePlain, class MakeSecure>
  wire_op(wire_marks& marks, bool is_secure, const exec::executor* read_on, MakePlain plain,
          MakeSecure secure)
      : marks_(&marks), read_on_(read_on), is_secure_(is_secure) {
    if (read_on != nullptr)
      marks.asked = read_on->now();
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
    else if (read_on_ != nullptr && *done.status != 0)
      hears(read_on_->now());
    return done;
  }

private:
  void hears(time::instant now) noexcept {
    constexpr time::duration a_wait = time::milliseconds(1);
    marks_->heard = true;
    if (now - marks_->asked >= a_wait)
      marks_->spoke = now;
  }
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
  const exec::executor* read_on_;
  const bool is_secure_;
  union {
    Plain plain_;
    Secure secure_;
  };
};

// The connection to one server: none, a plain one, or with `WithTls` a secure one. What it was
// moved from is none.
template <io::converted_stream Plain, bool WithTls>
class line {
  struct never {}; // stands for the secure stream of a client that has none
  using secure_type = std::conditional_t<WithTls, std::optional<tls::secure_stream<Plain>>, never>;

public:
  line() noexcept = default;
  explicit line(Plain made) noexcept : plain(std::move(made)) {}
  explicit line(tls::secure_stream<Plain> made) noexcept
    requires WithTls
      : secure(std::move(made)) {}
  line(line&& other) noexcept : plain(std::move(other.plain)), secure(std::move(other.secure)) {
    other.close();
  }
  line& operator=(line&& other) noexcept {
    plain = std::move(other.plain);
    secure = std::move(other.secure);
    other.close();
    return *this;
  }
  ~line() = default;

  [[nodiscard]] bool is_open() const noexcept { return plain.has_value() || is_secure(); }
  [[nodiscard]] bool is_secure() const noexcept {
    if constexpr (WithTls)
      return secure.has_value();
    else
      return false;
  }
  // The last second, since 1970, in which the server is who it said; without a certificate the
  // last there is.
  [[nodiscard]] std::int64_t certificate_ends() const noexcept {
    if constexpr (WithTls)
      if (secure)
        return secure->certificate_ends();
    return std::numeric_limits<std::int64_t>::max();
  }
  void close() noexcept {
    plain.reset();
    if constexpr (WithTls)
      secure.reset();
  }
  // Hangs up. A secure connection says goodbye first, as RFC 9112, 9.8 asks of every client, also
  // of one that has not read all; one that broke has nobody to say it to.
  void say_goodbye() noexcept {
    if constexpr (WithTls) {
      if (secure) {
        try {
          secure->shutdown_write();
        } catch (const failure&) { // it is gone already
          close();
        }
      }
    }
    close();
  }

  std::optional<Plain> plain; // or this or the next, or none
  [[no_unique_address]] secure_type secure;
};

// A line as an io::byte_stream in the form that http takes, whose failures are values.
template <io::converted_stream Plain, bool WithTls>
class wire {
public:
  using line_type = line<Plain, WithTls>;
  explicit wire(const exec::executor& loop) noexcept : loop_(&loop) {}
  void open(line_type made) noexcept {
    marks = {};
    line_ = std::move(made);
  }
  [[nodiscard]] bool is_open() const noexcept { return line_.is_open(); }
  // The connection, for the next request; none is open after it.
  [[nodiscard]] line_type take() noexcept { return std::move(line_); }
  [[nodiscard]] const line_type& below() const noexcept { return line_; }
  void close() noexcept { line_.say_goodbye(); }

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
    const auto plain = [&] { return io::make_legacy_op([&] { return call(*line_.plain); }); };
    using plain_op = decltype(plain());
    const exec::executor* const read_on = reads ? loop_ : nullptr;
    if constexpr (WithTls) {
      const auto secure = [&] { return io::make_legacy_op([&] { return call(*line_.secure); }); };
      return wire_op<plain_op, decltype(secure())>(marks, line_.is_secure(), read_on, plain,
                                                   secure);
    } else {
      return wire_op<plain_op, plain_op>(marks, false, read_on, plain, plain);
    }
  }

  const exec::executor* loop_;
  line_type line_;
};

} // namespace vtr::web::detail
