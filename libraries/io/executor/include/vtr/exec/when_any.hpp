// Several tasks at once, of which one decides. Two calls, for two uses:
//
//   // Work beside a service: whoever ends first ends it all.
//   co_await exec::when_any([&](auto stop) { return serve(listener, stop); },
//                           [&](auto stop) { return ctrl_c(stop); });
//   // One question put to two: the first answer counts, and one of them may fail.
//   const auto heard = co_await exec::first_answer([&](auto stop) { return ask(near, stop); },
//                                                  [&](auto stop) { return ask(far, stop); });
//
// Each call gets the race's token and returns a task. When the race is decided the others
// are asked to stop, and the await gives the winner once all have ended: a race takes as
// long as its slowest task needs to stop. What each end of a task means:
//
//   a task                                    | when_any             | first_answer
//   ------------------------------------------|----------------------|--------------------
//   returns a value, or nothing (task<void>)  | wins                 | wins
//   returns a "no" (vtr/io/no.hpp): false, an | wins, with that      | the others go on
//     empty optional, an error, `canceled`    |   value              |
//   throws                                    | ends it: rethrown    | the others go on
//   nobody won                                | only when stopped    | rethrows the first
//                                             |   from outside       |   failure, if any
//
// With the program's own token in front, `when_any(stop, ...)`, both stop when it does. Then
// nobody has won, unless a task finished in spite of it and its result says so: a task<bool>
// with true, but not a task<void>, which cannot say it.
//
// `when_any(source, tasks...)`, for tasks that were made with the token of a source of the
// caller's, is the older form: it gives the index alone, and no results.
//
// Separate header: code that does not race carries none of it.
#pragma once

#include <concepts>
#include <coroutine>
#include <cstddef>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>
#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/join.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/detail/calls.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/no.hpp>

namespace vtr::exec {

// What a race gives; it converts to bool: whether somebody won.
template <class T>
struct winner {
  static constexpr std::size_t nobody = static_cast<std::size_t>(-1);
  std::size_t index = nobody; // the place of the call that gave `value`
  bool won = false;
  // What the winner returned; when nobody won, the first "no", so that an error can be read.
  // vtr::nothing for a task that returns nothing, and a std::variant with an alternative for
  // each call when they return different types.
  T value;
  explicit operator bool() const noexcept { return won; }
};

namespace detail {

enum class race_rule : bool { first_end, first_answer };

template <class... T>
struct race_value {
  using type = std::variant<value_or_nothing<T>...>;
};
template <class First, class... Rest>
  requires(std::same_as<First, Rest> && ...)
struct race_value<First, Rest...> {
  using type = value_or_nothing<First>;
};

// The race's token, and what has been decided. The program's token stops the race through it.
template <class Value>
class contest : io::cancel_registration {
public:
  explicit contest(io::cancel_token stop) noexcept {
    if (stop.requested())
      stopped(this);
    else
      stop.register_callback(*this, &stopped);
  }
  [[nodiscard]] io::cancel_token token() noexcept { return source_.token(); }

  // The task of call `I` has ended with a value: the first that wins stays, and until there
  // is one, the first "no".
  template <race_rule Rule, std::size_t I, class T>
  void ended(T&& value) noexcept {
    if (won_)
      return;
    const bool yes = wins<Rule>(value);
    if (!yes && value_)
      return;
    won_ = yes;
    index_ = I;
    if constexpr (requires { Value(std::in_place_index<I>, std::forward<T>(value)); })
      value_.emplace(std::in_place_index<I>, std::forward<T>(value));
    else
      value_.emplace(std::forward<T>(value));
    if (yes)
      decide();
  }
  // Asks the rest to stop.
  void decide() noexcept { source_.request_cancel(); }
  [[nodiscard]] bool won() const noexcept { return won_; }
  [[nodiscard]] winner<Value> take() { return {index_, won_, std::move(*value_)}; }

private:
  template <race_rule Rule, class T>
  [[nodiscard]] bool wins(T& value) const noexcept {
    // Stopped from outside, a task that ends has most likely been cut short, and only a
    // result that could have said no says that it was not.
    if (stopped_)
      return io::can_say_no<T> && io::is_answer(value);
    return Rule == race_rule::first_end || io::is_answer(value);
  }
  static void stopped(io::cancel_registration* r) noexcept {
    auto* self = static_cast<contest*>(r);
    self->stopped_ = true; // without effect on a race that was won
    self->source_.request_cancel();
  }

  io::cancel_source source_;
  std::size_t index_ = winner<Value>::nobody;
  bool won_ = false;     // value_ is the winner's; otherwise the first "no", if there is one
  bool stopped_ = false; // the program asked all to stop
  std::optional<Value> value_;
};

template <race_rule Rule, std::size_t I, class Value>
struct race_sink {
  contest<Value>* race;
  template <class T>
  void operator()(join_state& all, ::vtr::detail::task_promise<T>& left) const noexcept {
    if (left.failure) [[unlikely]] {
      all.keep(left.failure);
      if constexpr (Rule == race_rule::first_end)
        race->decide();
    } else if constexpr (std::is_void_v<T>) {
      race->template ended<Rule, I>(nothing{});
    } else {
      race->template ended<Rule, I>(left.take());
    }
  }
};

// What both calls return: awaited once, at once.
template <race_rule Rule, class Value, std::size_t N>
class [[nodiscard]] race_awaiter {
public:
  template <class... Front, class... Call>
  race_awaiter(io::cancel_token stop, const frames_front<Front...>& frames, Call&... call)
      : race_(stop), row_(call_each(
                         std::make_index_sequence<N>{}, frames, race_.token(),
                         [this]<std::size_t I>(std::integral_constant<std::size_t, I>) {
                           return race_sink<Rule, I, Value>{&race_};
                         },
                         call...)) {}
  race_awaiter(const race_awaiter&) = delete;
  race_awaiter& operator=(const race_awaiter&) = delete;

  bool await_ready() const noexcept { return false; }
  template <class P>
  [[gnu::always_inline]] bool await_suspend(std::coroutine_handle<P> parent) noexcept {
    static_assert(is_async_frame_promise<P>,
                  "a race is awaited from a coroutine whose promise derives first from "
                  "vtr::async_frame (vtr/coro/async_frame.hpp)");
    return row_.start(parent);
  }
  winner<Value> await_resume() {
    if (Rule == race_rule::first_end || !race_.won())
      row_.rethrow_failure();
    return race_.take();
  }

private:
  contest<Value> race_;
  join_row<N> row_; // last: its tasks let go of the token before the source goes
};

template <race_rule Rule, class... Front, stoppable_call... Call>
auto race(io::cancel_token stop, const frames_front<Front...>& frames, Call&... call) {
  return race_awaiter<Rule, typename race_value<answer_of<Call>...>::type, sizeof...(Call)>(
      stop, frames, call...);
}

} // namespace detail

// Await it at once (`co_await exec::when_any(...)`). Each call is called here, once, and not
// kept: it returns a task, and is no coroutine itself. Destroying the coroutine that awaits
// destroys the tasks that have not ended.
// Allocates one frame around each task, beside the task's own, from the default pool or from
// `frames`, and has none of its own.
// Throws: what a task let escape, as the table says; out_of_space when a frame is refused,
// and what a call throws, and then no task has run.
template <detail::stoppable_call... Call>
  requires(sizeof...(Call) > 0)
auto when_any(Call&&... call) {
  return detail::race<detail::race_rule::first_end>({}, std::tuple<>{}, call...);
}
// The same, and `stop`, the program's own token, stops the race.
template <detail::stoppable_call... Call>
  requires(sizeof...(Call) > 0)
auto when_any(io::cancel_token stop, Call&&... call) {
  return detail::race<detail::race_rule::first_end>(stop, std::tuple<>{}, call...);
}
// The same, with the frames around the tasks from `frames`, as a coroutine's
// (vtr/coro/frame.hpp).
template <class Frames, detail::stoppable_call... Call>
  requires(sizeof...(Call) > 0)
auto when_any(std::allocator_arg_t, Frames& frames, io::cancel_token stop, Call&&... call) {
  return detail::race<detail::race_rule::first_end>(
      stop, detail::named_frames<Frames>{std::allocator_arg, frames}, call...);
}

// As when_any, but a "no" and a failure leave the race open to the others.
template <detail::stoppable_call... Call>
  requires(sizeof...(Call) > 0)
auto first_answer(Call&&... call) {
  return detail::race<detail::race_rule::first_answer>({}, std::tuple<>{}, call...);
}
template <detail::stoppable_call... Call>
  requires(sizeof...(Call) > 0)
auto first_answer(io::cancel_token stop, Call&&... call) {
  return detail::race<detail::race_rule::first_answer>(stop, std::tuple<>{}, call...);
}
template <class Frames, detail::stoppable_call... Call>
  requires(sizeof...(Call) > 0)
auto first_answer(std::allocator_arg_t, Frames& frames, io::cancel_token stop, Call&&... call) {
  return detail::race<detail::race_rule::first_answer>(
      stop, detail::named_frames<Frames>{std::allocator_arg, frames}, call...);
}

namespace detail {
struct race_state {
  io::cancel_source* src;
  std::size_t winner = static_cast<std::size_t>(-1);
};
// Ends the race for its entry when destroyed: on the entry's return, and in the unwinding
// of a throw out of it.
struct race_finish {
  race_state* st;
  std::size_t index;
  race_finish(race_state* state, std::size_t entry) noexcept : st(state), index(entry) {}
  race_finish(const race_finish&) = delete;
  race_finish& operator=(const race_finish&) = delete;
  ~race_finish() {
    if (st->winner == static_cast<std::size_t>(-1)) {
      st->winner = index;
      st->src->request_cancel();
    }
  }
};
inline task<void> race_entry(task<void> t, race_state* st, std::size_t index) {
  const race_finish finish{st, index};
  co_await std::move(t);
}
template <std::size_t... I, class... T>
task<std::size_t> when_any_impl(std::index_sequence<I...>, io::cancel_source& src, T... tasks) {
  race_state st{&src};
  co_await when_all(race_entry(std::move(tasks), &st, I)...);
  co_return st.winner;
}
} // namespace detail

// The older form: the first task to end, by returning or by throwing, requests cancellation
// on `src`, and the await gives its index once all have ended.
// Throws: the first exception a task let escape, once all have finished.
template <class... T>
  requires(sizeof...(T) > 0 && (std::same_as<T, task<void>> && ...))
task<std::size_t> when_any(io::cancel_source& src, VTR_CORO_AWAIT_ELIDABLE_ARGUMENT T... tasks) {
  return detail::when_any_impl(std::index_sequence_for<T...>{}, src, std::move(tasks)...);
}

} // namespace vtr::exec
