// What http::client reads and writes under a web::client: the connection, plain or secure, and
// the time, which ends when the program says stop.
#pragma once

#include <algorithm>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <optional>
#include <string_view>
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

// Finds where heads end in what comes: at an empty line. http does not say that something came
// behind a head that has no body.
class head_ends {
public:
  void see(std::string_view more) noexcept {
    while (!more.empty()) {
      if (matched_ == 0) {
        const std::size_t at = more.find('\r');
        if (at == std::string_view::npos) {
          at_one_ = false;
          return;
        }
        more.remove_prefix(at);
      }
      const char c = more.front();
      more.remove_prefix(1);
      if (c == (matched_ % 2 == 0 ? '\r' : '\n'))
        ++matched_;
      else
        matched_ = c == '\r' ? 1 : 0;
      at_one_ = matched_ == 4;
      if (at_one_) {
        ++count_;
        matched_ = 0;
      }
    }
  }
  // Whether exactly `heads` came, and nothing behind them.
  [[nodiscard]] bool only(std::uint64_t heads) const noexcept { return at_one_ && count_ == heads; }

private:
  std::uint64_t count_ = 0;
  int matched_ = 0;     // characters of CR LF CR LF, 0 to 3
  bool at_one_ = false; // the last byte ended a head
};

// What a wire saw.
struct wire_marks {
  bool heard = false;          // a byte of the server came
  std::optional<errc> failure; // how the last read or write failed, if one did
  head_ends heads;             // of the answer that is being read
};

// What an operation of a wire is for: http's, or an ear beside its writes, whose failure and
// bytes are nobody's yet.
enum class wire_use : std::uint8_t { reads, writes, listens };

// A read or write of one of two streams, chosen when it is made, or one that has ended already.
template <class Plain, class Secure>
class wire_op {
  using result_type = io::completion<std::size_t>;
  enum class form : std::uint8_t { plain, secure, ended };

public:
  // `plain()` or `secure()` returns the operation, which is built in place.
  template <class MakePlain, class MakeSecure>
  wire_op(wire_marks& marks, bool is_secure, wire_use use, MakePlain plain, MakeSecure secure)
      : marks_(&marks), form_(is_secure ? form::secure : form::plain), use_(use) {
    if (is_secure)
      ::new (&secure_) Secure(secure());
    else
      ::new (&plain_) Plain(plain());
  }
  wire_op(wire_marks& marks, wire_use use, result_type ended) noexcept
      : marks_(&marks), form_(form::ended), use_(use), ended_(std::move(ended)) {}
  wire_op(const wire_op&) = delete;
  wire_op& operator=(const wire_op&) = delete;
  ~wire_op() {
    if (form_ == form::ended)
      ended_.~result_type();
    else if (form_ == form::secure)
      secure_.~Secure();
    else
      plain_.~Plain();
  }

  bool await_ready() noexcept {
    if (form_ == form::ended)
      return true;
    return form_ == form::secure ? secure_.await_ready() : plain_.await_ready();
  }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> waiter) noexcept {
    return form_ == form::secure ? suspend(secure_, waiter) : suspend(plain_, waiter);
  }
  result_type await_resume() {
    auto done = form_ == form::ended    ? std::move(ended_)
                : form_ == form::secure ? secure_.await_resume()
                                        : plain_.await_resume();
    if (!done.status) {
      if (use_ != wire_use::listens)
        marks_->failure = done.status.error();
    } else if (use_ != wire_use::writes && *done.status != 0) {
      marks_->heard = true;
      if (use_ == wire_use::reads) {
        const auto came = done.buffer.bytes().last(*done.status);
        marks_->heads.see({reinterpret_cast<const char*>(came.data()), came.size()});
      }
    }
    return done;
  }

private:
  // The three forms of await_suspend as the one that says whom to go on with.
  template <class Op>
  static std::coroutine_handle<> suspend(Op& op, std::coroutine_handle<> waiter) noexcept {
    using next = decltype(op.await_suspend(waiter));
    if constexpr (std::is_void_v<next>) {
      op.await_suspend(waiter);
      return std::noop_coroutine();
    } else if constexpr (std::is_same_v<next, bool>) {
      const bool waits = op.await_suspend(waiter);
      return waits ? std::coroutine_handle<>(std::noop_coroutine()) : waiter;
    } else {
      return op.await_suspend(waiter);
    }
  }

  wire_marks* marks_;
  const form form_;
  const wire_use use_;
  union {
    Plain plain_;
    Secure secure_;
    result_type ended_;
  };
};

// The connection to one server: none, a plain one, or with `WithTls` a secure one. What it was
// moved from is none.
template <io::converted_stream Plain, bool WithTls>
class server_line { // web-server has its own `line` in this namespace
  struct never {};  // stands for the secure stream of a client that has none
  using secure_type = std::conditional_t<WithTls, std::optional<tls::secure_stream<Plain>>, never>;

public:
  server_line() noexcept = default;
  explicit server_line(Plain made) noexcept : plain(std::move(made)) {}
  explicit server_line(tls::secure_stream<Plain> made) noexcept
    requires WithTls
      : secure(std::move(made)) {}
  server_line(server_line&& other) noexcept
      : plain(std::move(other.plain)), secure(std::move(other.secure)) {
    other.close();
  }
  server_line& operator=(server_line&& other) noexcept {
    plain = std::move(other.plain);
    secure = std::move(other.secure);
    other.close();
    return *this;
  }
  ~server_line() = default;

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
  using line_type = server_line<Plain, WithTls>;
  void open(line_type made) noexcept {
    marks = {};
    early_ = {};
    line_ = std::move(made);
  }
  [[nodiscard]] bool is_open() const noexcept { return line_.is_open(); }
  // The connection, for the next request; none is open after it.
  [[nodiscard]] line_type take() noexcept { return std::move(line_); }
  [[nodiscard]] const line_type& below() const noexcept { return line_; }
  void close() noexcept {
    early_ = {};
    line_.say_goodbye();
  }

  auto read(vtr::lease buffer, io::cancel_token token = {}) {
    const std::size_t count = std::min<std::size_t>(early_.size(), buffer.tailroom());
    if (count != 0) {
      std::memcpy(buffer.append(count).data(), early_.bytes().data(), count);
      early_.trim_front(count);
      if (early_.size() == 0)
        early_ = {};
    }
    return make(wire_use::reads, count, buffer,
                [&](auto& stream) { return stream.read(std::move(buffer), token); });
  }
  auto write(vtr::lease buffer, io::cancel_token token = {},
             io::write_option option = io::write_option::none) {
    return make(wire_use::writes, swallows ? buffer.size() : 0, buffer,
                [&](auto& stream) { return stream.write(std::move(buffer), token, option); });
  }
  // A read beside a write, by one who gives what comes back with `hear_first`.
  auto listen(vtr::lease buffer, io::cancel_token token) {
    return make(wire_use::listens, 0, buffer,
                [&](auto& stream) { return stream.read(std::move(buffer), token); });
  }
  // `came` is what the next reads give, before anything that comes from here on.
  void hear_first(vtr::lease came) noexcept { early_ = std::move(came); }
  io::result<void> shutdown_write() noexcept {
    return std::unexpected(io::error::invalid_argument); // http/1.1 never half closes
  }

  wire_marks marks;
  bool swallows = false; // while this is so nothing is sent, and every write says that it was

private:
  // `call(stream)`, or when `ended` bytes are done with already, that.
  template <class Call>
  auto make(wire_use use, std::size_t ended, vtr::lease& buffer, Call call) {
    const auto plain = [&] { return io::make_legacy_op([&] { return call(*line_.plain); }); };
    using plain_op = decltype(plain());
    if constexpr (WithTls) {
      const auto secure = [&] { return io::make_legacy_op([&] { return call(*line_.secure); }); };
      using op = wire_op<plain_op, decltype(secure())>;
      if (ended != 0)
        return op(marks, use, {ended, std::move(buffer)});
      return op(marks, line_.is_secure(), use, plain, secure);
    } else {
      using op = wire_op<plain_op, plain_op>;
      if (ended != 0)
        return op(marks, use, {ended, std::move(buffer)});
      return op(marks, false, use, plain, plain);
    }
  }

  line_type line_;
  vtr::lease early_; // came while a request went out, and nobody has read it
};

} // namespace vtr::web::detail
