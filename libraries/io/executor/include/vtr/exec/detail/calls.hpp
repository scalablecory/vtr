// What exec::when_all, exec::when_any and exec::first_answer have in common: calls that take
// the token of whoever awaits them all, and return a task.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/coro/join.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::exec::detail {

template <class Given>
inline constexpr bool is_a_task = false;
template <class T>
inline constexpr bool is_a_task<task<T>> = true;

// Called once with a token, it returns a task that asks the token whether to go on.
template <class Call>
concept stoppable_call = std::invocable<Call&, io::cancel_token> &&
                         is_a_task<std::invoke_result_t<Call&, io::cancel_token>>;

template <class Given>
struct answer {};
template <class T>
struct answer<task<T>> {
  using type = T;
};
// What a call's task returns.
template <stoppable_call Call>
using answer_of = typename answer<std::invoke_result_t<Call&, io::cancel_token>>::type;

// Where the frames around the tasks come from: std::allocator_arg and the memory, or, for
// the default pool, nothing.
template <class... Front>
using frames_front = std::tuple<Front&...>;
template <class Frames>
using named_frames = frames_front<const std::allocator_arg_t, Frames>;

// Calls each call, and makes the frame around its task: `make_sink(place)`, with the call's
// place as an integral constant, says what becomes of what it returns.
// Throws: what a call throws, and out_of_space; the frames made until then are gone.
template <std::size_t... I, class... Front, class MakeSink, class... Call>
std::array<joined_task, sizeof...(Call)>
call_each(std::index_sequence<I...>, const frames_front<Front...>& frames, io::cancel_token stop,
          MakeSink make_sink, Call&... call) {
  return std::apply(
      [&](Front&... front) {
        return std::array<joined_task, sizeof...(Call)>{
            join_one(front..., call(stop), make_sink(std::integral_constant<std::size_t, I>{}))...};
      },
      frames);
}

} // namespace vtr::exec::detail
