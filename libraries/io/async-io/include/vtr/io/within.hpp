// A limit for any call that takes a cancel_token (decision 0243, rule 3):
//
//   const auto got = co_await io::within(time, time::milliseconds(100),
//                                        [&](auto stop) { return line.wait_level(false, stop); });
//
// When the limit ends the call, its error is `timed_out` where the call says `canceled`. A
// second form takes the program's own token as well, and whichever came first gives the
// name: `canceled` stays what the program asked for.
//
// The limit counts from the call to `within`, whose result is awaited at once. It asks the
// call to stop, as every cancellation does, and the call ends when it has: a call that
// ignores its token is not cut short, and one that finished in spite of the limit gives what
// it has. A limit of zero or less starts the call and asks at the executor's next turn.
//
// Where the error is found: in a std::expected; in what holds one, or a code of its own,
// through a function beside the type, found by argument-dependent lookup, that returns a
// reference to it:
//
//   inline status& outcome_of(result& answer) noexcept { return answer.code; }
//
// The code's enumeration has `canceled` and `timed_out`. A result without either does not
// compile, with a sentence that says what is missing. What the call throws passes through.
//
// Nothing is allocated and there is no frame of its own: the awaiter holds the call's, a
// deadline of the timer service and a cancel_source. A task that is the call has a frame, as
// every task that is not awaited where it is called.
#pragma once

#include <concepts>
#include <coroutine>
#include <type_traits>
#include <utility>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>

namespace vtr::io {

// A completion's outcome is its status.
template <class T>
constexpr outcome<T>& outcome_of(completion<T>& done) noexcept {
  return done.status;
}

namespace detail {

// The one token a limited call gets, behind the program's token and the limit.
class limit_source : cancel_registration {
public:
  explicit limit_source(cancel_token stop) noexcept {
    if (stop.requested())
      stopped(this);
    else
      stop.register_callback(*this, &stopped);
  }

  cancel_source& source() noexcept { return source_; }
  // Whether the limit asked the call to stop, and the program had not before it.
  [[nodiscard]] bool limit_came_first() const noexcept { return source_.requested() && !stopped_; }

private:
  static void stopped(cancel_registration* r) noexcept {
    auto* self = static_cast<limit_source*>(r);
    if (self->source_.requested())
      return;
    self->stopped_ = true;
    self->source_.request_cancel();
  }
  cancel_source source_;
  bool stopped_ = false; // the program's token came before the limit
};

template <class R>
concept holds_expected = requires(R& r) {
  typename R::unexpected_type;
  { r.has_value() } -> std::same_as<bool>;
  { r.error() } -> std::same_as<typename R::error_type&>;
};
template <class R>
concept names_outcome = requires(R& r) {
  outcome_of(r);
  requires std::is_lvalue_reference_v<decltype(outcome_of(r))>;
};

// The type of the code that says how a call ended; void when there is none to be found.
template <class R>
struct outcome_code {
  using type = void;
};
template <class R>
  requires std::is_enum_v<R>
struct outcome_code<R> {
  using type = R;
};
template <holds_expected R>
struct outcome_code<R> : outcome_code<typename R::error_type> {};
template <class R>
  requires(!holds_expected<R> && !std::is_enum_v<R> && names_outcome<R>)
struct outcome_code<R>
    : outcome_code<std::remove_cvref_t<decltype(outcome_of(std::declval<R&>()))>> {};

template <class E>
concept names_limit = requires {
  { E::canceled } -> std::convertible_to<E>;
  { E::timed_out } -> std::convertible_to<E>;
};

// `canceled` becomes `timed_out`; anything else stays.
template <class R>
constexpr void name_limit(R& result) noexcept {
  if constexpr (std::is_enum_v<R>) {
    if (result == R::canceled)
      result = R::timed_out;
  } else if constexpr (holds_expected<R>) {
    if (!result.has_value())
      name_limit(result.error());
  } else {
    name_limit(outcome_of(result));
  }
}

template <class Op>
concept is_awaiter = requires(Op& op) {
  { op.await_ready() } -> std::convertible_to<bool>;
};

// What the call returned, in place, and the awaiter that a task gives for it.
template <class Op>
struct limited_call {
  template <class Call>
  limited_call(Call& call, cancel_token token)
      : op(call(token)), started(std::move(op).operator co_await()) {}
  auto& awaiter() noexcept { return started; }
  Op op;
  decltype(std::declval<Op>().operator co_await()) started;
};
template <is_awaiter Op>
struct limited_call<Op> {
  template <class Call>
  limited_call(Call& call, cancel_token token) : op(call(token)) {}
  auto& awaiter() noexcept { return op; }
  Op op;
};

} // namespace detail

// What `within` returns: awaited once, at once. `time` outlives it.
template <timer_service Timers, class Op>
class [[nodiscard]] within_awaiter {
  using call_type = detail::limited_call<Op>;
  using result_type =
      std::remove_cvref_t<decltype(std::declval<call_type&>().awaiter().await_resume())>;
  using code_type = typename detail::outcome_code<result_type>::type;
  static_assert(!std::is_void_v<code_type>,
                "io::within finds no error in what this call returns, so it could not say that "
                "the time was up: return a std::expected, or write outcome_of(result&) beside "
                "the type, which returns a reference to its code");
  static_assert(std::is_void_v<code_type> || detail::names_limit<code_type>,
                "io::within needs `canceled` and `timed_out` in this call's error enumeration");

public:
  template <class Call>
  within_awaiter(Timers& time, time::instant end, cancel_token stop, Call& call)
      : asked_(stop), limit_(time, asked_.source(), end), call_(call, asked_.source().token()) {}
  within_awaiter(const within_awaiter&) = delete;
  within_awaiter& operator=(const within_awaiter&) = delete;

  bool await_ready() noexcept(noexcept(std::declval<call_type&>().awaiter().await_ready())) {
    return call_.awaiter().await_ready();
  }
  template <class Promise>
  decltype(auto) await_suspend(std::coroutine_handle<Promise> waiter) noexcept(
      noexcept(std::declval<call_type&>().awaiter().await_suspend(waiter))) {
    return call_.awaiter().await_suspend(waiter);
  }
  result_type await_resume() {
    result_type result = call_.awaiter().await_resume();
    if (asked_.limit_came_first())
      detail::name_limit(result);
    return result;
  }

private:
  detail::limit_source asked_;
  typename Timers::deadline limit_;
  call_type call_; // last: it lets go of the token before the source goes
};

// `call(token)` for at most `limit`. `call` is called here, once, and not kept: it returns
// an operation or a task, and is no coroutine itself. Throws: what `call` and what it
// returned throw.
template <timer_service Timers, std::invocable<cancel_token> Call>
auto within(Timers& time, time::duration limit, Call&& call) {
  using op = std::invoke_result_t<Call&, cancel_token>;
  return within_awaiter<Timers, op>(time, time.now() + limit, cancel_token{}, call);
}
// The same, and `stop`, the program's own token, ends the call too.
template <timer_service Timers, std::invocable<cancel_token> Call>
auto within(Timers& time, time::duration limit, cancel_token stop, Call&& call) {
  using op = std::invoke_result_t<Call&, cancel_token>;
  return within_awaiter<Timers, op>(time, time.now() + limit, stop, call);
}

} // namespace vtr::io
