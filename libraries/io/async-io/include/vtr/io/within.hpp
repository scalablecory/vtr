// A limit for any call that takes a cancel_token (decision 0243, rule 3):
//
//   const auto got = co_await io::within(time, time::milliseconds(100),
//                                        [&](auto stop) { return line.wait_level(false, stop); });
//   const bool opened = co_await io::within(ex, time::seconds(5),
//                                           [&](auto stop) { return open_valve(ex, 2, stop); });
//
// The await gives what the call gave: a false or an empty std::optional when the time was
// up, or an error, which is `timed_out` where the call says `canceled`. A second form takes
// the program's own token as well, and whichever came first gives the name: `canceled` stays
// what the program asked for. For a call that returns nothing, as a
// task<void> does, the await gives a bool: true when it ended without having been asked.
//
// The limit counts from the call to `within`, whose result is awaited at once. It asks the
// call to stop, as every cancellation does, and the call ends when it has. So the limit is
// as good as the slowest thing in the call: one that ignores its token is not cut short, and
// one that finished in spite of the limit gives what it has. A limit of zero or less starts
// the call and asks at the executor's next turn.
//
// The result must be able to say that the time was up (vtr/io/no.hpp): a bool, a
// std::optional, a std::expected, or a code with `canceled` and `timed_out`, its own or what
// outcome_of finds in it. Another does not compile, with a sentence that says what is
// missing. A false does not say why; where the caller has to know, return a
// std::optional<bool>. What the call throws passes through.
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
#include <vtr/io/no.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>

namespace vtr::io {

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
  static_assert(std::is_void_v<result_type> || !std::is_void_v<code_type> ||
                    can_say_no<result_type>,
                "io::within: what this call returns cannot say that the time was up: return a "
                "std::optional of it or a std::expected, or write outcome_of(result&) beside "
                "the type, which returns a reference to its code");
  static_assert(std::is_void_v<code_type> || detail::names_limit<code_type>,
                "io::within needs `canceled` and `timed_out` in this call's error enumeration");

public:
  template <class Call>
  within_awaiter(Timers& time, time::instant until, cancel_token stop, Call& call)
      : asked_(stop), limit_(time, asked_.source(), until), call_(call, asked_.source().token()) {}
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
  auto await_resume() {
    if constexpr (std::is_void_v<result_type>) {
      call_.awaiter().await_resume();
      return !asked_.source().requested();
    } else {
      result_type result = call_.awaiter().await_resume();
      if constexpr (!std::is_void_v<code_type>)
        if (asked_.limit_came_first())
          detail::name_limit(result);
      return result;
    }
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
