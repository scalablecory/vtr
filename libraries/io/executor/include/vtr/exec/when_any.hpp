// Structured race: runs tasks concurrently; the first to finish requests cancellation on a
// caller-supplied source (which the tasks were given tokens from), and the race completes
// when every task has finished. Returns the index of the winner. Separate header: code that
// does not race carries none of it.
//
// A task that throws also ends the race: the first to end, by returning or by throwing,
// is the winner and requests cancellation. Once every task has finished, the first
// exception is rethrown (when_all's rule; later ones are released) and no index is
// returned.
#pragma once

#include <cstddef>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::exec {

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

template <class... T>
  requires(sizeof...(T) > 0 && (std::same_as<T, task<void>> && ...))
task<std::size_t> when_any(io::cancel_source& src, VTR_CORO_AWAIT_ELIDABLE_ARGUMENT T... tasks) {
  return detail::when_any_impl(std::index_sequence_for<T...>{}, src, std::move(tasks)...);
}

} // namespace vtr::exec
