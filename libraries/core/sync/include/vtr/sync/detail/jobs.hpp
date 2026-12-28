// What sync::workers asks of a job, and where it leaves its answer (workers.hpp).
#pragma once

#include <atomic>
#include <exception>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/coro/join.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/sync/detail/threads.hpp>

namespace vtr::sync {

// A job that takes one can ask, between two steps, whether it is to stop:
//
//   co_await crew.run(stop, [&](sync::stop_asked stopped) {
//     for (page& one : book) {
//       if (stopped)
//         return false;
//       print(one);
//     }
//     return true;
//   });
class stop_asked {
public:
  explicit stop_asked(const std::atomic<bool>& flag) noexcept : flag_(&flag) {}
  explicit operator bool() const noexcept { return flag_->load(std::memory_order_acquire); }

private:
  const std::atomic<bool>* flag_; // the thread's, for as long as the job runs
};

namespace detail {

template <class T>
inline constexpr bool is_task = false;
template <class T>
inline constexpr bool is_task<task<T>> = true;

// What a job gives when it is called with `Args`, after a stop_asked if it takes one.
template <class Work, class... Args>
struct job_traits {
  static constexpr bool looks = std::is_invocable_v<Work, stop_asked, Args...>;
  static constexpr bool calls = looks || std::is_invocable_v<Work, Args...>;
  static consteval auto given() {
    if constexpr (looks)
      return std::type_identity<std::invoke_result_t<Work, stop_asked, Args...>>();
    else if constexpr (calls)
      return std::type_identity<std::invoke_result_t<Work, Args...>>();
    else
      return std::type_identity<void>();
  }
  using raw = typename decltype(given())::type;
  using type = std::remove_cvref_t<raw>;
  static_assert(!std::is_reference_v<raw>,
                "sync::workers: a job gives its answer by value, not a reference");
  static_assert(!is_task<type>,
                "sync::workers: a job is no coroutine. A task belongs to the loop: co_await it "
                "there");
  static_assert(std::is_void_v<raw> || std::is_move_constructible_v<type>,
                "sync::workers: the answer of a job must be movable, to come back to the task");
};

// The answer of a run that can be stopped: an io::result, and never one within another.
template <class T>
struct stoppable {
  using type = io::result<T>;
};
template <class T>
struct stoppable<io::result<T>> {
  using type = io::result<T>;
};
// An expected whose error is another: within an io::result, `if (answer)` would be true for a
// job that failed.
template <class T>
inline constexpr bool own_error = false;
template <class T, class Error>
inline constexpr bool own_error<std::expected<T, Error>> = !std::is_same_v<Error, io::error>;

// Where a job leaves its answer or its failure, on its thread, and its task takes it.
template <class T>
struct outcome_of {
  std::optional<value_or_nothing<T>> value;
  std::exception_ptr failure;

  template <class Call>
  void fill(Call call) noexcept {
    try {
      if constexpr (std::is_void_v<T>) {
        call();
        value.emplace();
      } else {
        value.emplace(call());
      }
    } catch (...) {
      failure = std::current_exception();
    }
  }
  // Throws: what the job threw.
  template <class Answer>
  Answer take() {
    if (failure)
      std::rethrow_exception(std::exchange(failure, nullptr));
    if constexpr (std::is_void_v<T>)
      return Answer();
    else
      return Answer(std::move(*value));
  }
};

// A job that owns all that it uses. On the heap: a stop may leave it behind.
template <class Function, class... Args>
struct own_job : job {
  using traits = job_traits<Function, Args...>;
  using given = typename traits::type;

  template <class... Given>
  explicit own_job(Function called, Given&&... arguments)
      : function(std::move(called)), args(std::forward<Given>(arguments)...) {
    this->call = [](job& mine) noexcept {
      auto& self = static_cast<own_job&>(mine);
      self.outcome.fill([&self] {
        return std::apply(
            [&self](Args&... each) {
              if constexpr (traits::looks)
                return std::invoke(std::move(self.function), stop_asked(*self.asked),
                                   std::move(each)...);
              else
                return std::invoke(std::move(self.function), std::move(each)...);
            },
            self.args);
      });
    };
    this->drop = [](job& mine) noexcept { delete static_cast<own_job*>(&mine); };
  }

  Function function;
  std::tuple<Args...> args;
  outcome_of<given> outcome{};
};

// What a job of its own may be: it has nothing of the task's with it.
template <class Function>
inline constexpr bool takes_nothing_along =
    std::is_empty_v<Function> || std::is_member_pointer_v<Function> ||
    (std::is_pointer_v<Function> && std::is_function_v<std::remove_pointer_t<Function>>);
// An argument, as it is given, whose copy only points to something: a std::span, a
// std::string_view, a std::ref.
template <class T>
inline constexpr bool is_reference_wrapper = false;
template <class T>
inline constexpr bool is_reference_wrapper<std::reference_wrapper<T>> = true;
template <class Given, class T = std::decay_t<Given>>
inline constexpr bool only_points =
    std::ranges::enable_borrowed_range<T> || is_reference_wrapper<T>;
// An array, whose copy would be its address. A string literal is one, and it would stay; but
// nothing tells it from a variable of the task.
template <class Given>
inline constexpr bool is_array = std::is_array_v<std::remove_reference_t<Given>>;
template <class T>
inline constexpr bool is_character = false;
template <>
inline constexpr bool is_character<char> = true;
template <>
inline constexpr bool is_character<wchar_t> = true;
template <>
inline constexpr bool is_character<char8_t> = true;
template <>
inline constexpr bool is_character<char16_t> = true;
template <>
inline constexpr bool is_character<char32_t> = true;
// A pointer to characters: some string's c_str().
template <class Given, class T = std::remove_cvref_t<Given>>
inline constexpr bool points_to_text =
    std::is_pointer_v<T> && is_character<std::remove_cv_t<std::remove_pointer_t<T>>>;
template <class T>
inline constexpr bool of_the_loop =
    is_task<T> || std::is_same_v<T, io::cancel_token> || std::is_same_v<T, exec::executor*>;

} // namespace detail
} // namespace vtr::sync
