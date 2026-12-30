// Runs so many tasks at once as a program finds out while it runs, and gives what they
// returned, in their order:
//
//   std::vector<vtr::task<int>> asks;
//   for (const int id : ids)
//     asks.push_back(price(shop, id));
//   const std::vector<int> cents = co_await vtr::when_all(std::move(asks));
//
// The results lie where the tasks did: they come in a vector with the same allocator. When
// the tasks return nothing, the await gives nothing either. Without a task it goes on at
// once. For a number that is known when the program is written: vtr/coro/when_all.hpp.
//
// Where there is no std::vector, in an image, a std::span of tasks that return nothing:
// each writes what it found where its caller wants it.
//
//   co_await vtr::when_all(std::span(asks)); // the tasks are gone then, the places empty
//
// The tasks run inline until they suspend, and whoever resumes the last one to finish
// resumes the parent. All of them are started: a program that must not ask for all at once
// hands them over in parts.
//
// The rest is as in when_all.hpp. The first exception is kept and rethrown from the await
// when all have finished, and later ones are released unseen; the other tasks run on, and
// what they returned is gone. A task's frame goes when the task ends, and with it what it was
// given by value: a permit that it held is free for the others. When that lets the next task
// go on at once, and so on, each stands on the stack of the one before: some 80 to 340 bytes
// a task, 40 to 168 KB for 500.
//
// Each task is one that has not been started: one that waits for something already would be
// resumed as if that had come. Nothing checks it.
//
// Allocates one frame for each task, beside the task's own: from the default pool, or, with
// `when_all(std::allocator_arg, frames, ...)`, from `frames`. A vector's results have their
// room twice, from the vector's allocator: where each is put when its task ends, in whatever
// order that is, and the vector that comes out.
#pragma once

#include <coroutine>
#include <cstddef>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/join.hpp>
#include <vtr/coro/task.hpp>
#if __STDC_HOSTED__
#include <optional>
#include <vector> // and std::allocator_traits, which every container's header has
#endif

namespace vtr {

namespace detail {

// The coroutine around one task of a row: the task goes on in it when it ends, and it frees
// the task and itself. While the wait lasts it owns the task and lies in the task's place, so
// that nobody searches for it. A walk from inside the task goes through it to the parent, as
// through a joined_task: its promise has the link where that one's has it.
struct row_note {
  struct promise_type : frame_allocation {
    unsigned char* join = nullptr;  // the join's address plus async_join_tag
    std::coroutine_handle<> work{}; // the task's frame, once this owns it
    const void* place = nullptr;    // where this lies, from the start to the task's end

    promise_type() noexcept = default;
    promise_type(const promise_type&) = delete;
    promise_type& operator=(const promise_type&) = delete;
    ~promise_type() {
      if (place != nullptr) [[unlikely]]
        vtr::panic("when_all: a task of the span was given up while it is waited for");
      if (work)
        work.destroy();
    }
    row_note get_return_object() noexcept {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_always initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    [[noreturn]] void unhandled_exception() noexcept { vtr::panic("a row's note threw"); }
  };
  using handle_type = std::coroutine_handle<promise_type>;
  handle_type frame;
};
static_assert(offsetof(row_note::promise_type, join) == offsetof(async_frame, continuation));
static_assert(alignof(row_note::promise_type) <= 2 * sizeof(void*));

// Takes what a task that returns nothing has left.
struct keep_only {
  void operator()(join_state& all, task_promise<void>& left) const noexcept {
    all.keep(left.failure);
  }
};

// What the frame around a task does when that has ended. Nothing resumes it after this.
template <class T, class Sink>
struct end_in_row {
  Sink sink;
  bool await_ready() noexcept { return false; }
  std::coroutine_handle<> await_suspend(row_note::handle_type self) noexcept {
    row_note::promise_type& mine = self.promise();
    auto& all = *reinterpret_cast<join_state*>(mine.join - async_join_tag);
    sink(all, std::coroutine_handle<task_promise<T>>::from_address(mine.work.address()).promise());
    auto& place = *static_cast<task<T>*>(const_cast<void*>(mine.place));
    if (place.handle().address() != self.address()) [[unlikely]]
      vtr::panic("when_all: a task of the span was moved away while it is waited for");
    (void)place.release();
    mine.place = nullptr;
    // With the task's frame go its parameters, which may end others of the row. This one
    // still counts, so none of them resumes the parent.
    self.destroy();
    return --all.remaining == 0 ? all.parent : std::noop_coroutine();
  }
  void await_resume() noexcept {}
};
template <class T, class Sink>
row_note note_end(Sink sink) {
  co_await end_in_row<T, Sink>{sink};
}
template <class T, class Frames, class Sink>
row_note note_end(std::allocator_arg_t, Frames& /*frames*/, Sink sink) {
  co_await end_in_row<T, Sink>{sink};
}

// Tasks in a row that somebody else has the room for, and who waits for them.
template <class T>
class [[nodiscard("co_await it: no task has run")]] when_all_row {
public:
  // `sink_of(i)` takes what the i-th task leaves, as join_one's sink does. `front` is
  // std::allocator_arg and the memory, or nothing.
  template <class SinkOf, class... Front>
  when_all_row(std::span<task<T>> given, SinkOf sink_of, Front&... front) : tasks_(given) {
    for (const task<T>& each : tasks_)
      if (!each.valid() || each.done())
        vtr::panic("when_all: a task in the row is empty, or has run already");
    // Until all are made each task refers to its own. A frame that is refused leaves the
    // tasks as they came.
    struct undo {
      std::span<task<T>> made;
      ~undo() {
        for (task<T>& each : made)
          std::exchange(each.handle().promise().continuation, std::noop_coroutine()).destroy();
      }
    } noted{};
    for (std::size_t i = 0; i < tasks_.size(); ++i) {
      const row_note note = note_end<T>(front..., sink_of(i));
      tasks_[i].handle().promise().continuation = note.frame;
      noted.made = tasks_.first(i + 1);
    }
    noted.made = {};
    for (task<T>& each : tasks_) {
      const auto note =
          row_note::handle_type::from_address(each.handle().promise().continuation.address());
      note.promise().join = link();
      note.promise().work = each.release();
      each = task<T>(task<T>::handle_type::from_address(note.address()));
    }
  }
  when_all_row(const when_all_row&) = delete;
  when_all_row& operator=(const when_all_row&) = delete;
  // Those that have not ended go, the last one first. One that another ends on its way out
  // still counts, but never resumes the parent: the one being destroyed is never counted.
  ~when_all_row() {
    for (std::size_t i = tasks_.size(); i-- > 0;)
      if (row_note::promise_type* const note = note_in(tasks_[i])) {
        note->place = nullptr;
        tasks_[i] = {};
      }
  }

  bool await_ready() noexcept { return tasks_.empty(); }
  // False when all have ended by the time all are started: the parent goes on.
  template <class P>
  [[gnu::always_inline]] bool await_suspend(std::coroutine_handle<P> parent) noexcept {
    static_assert(is_async_frame_promise<P>,
                  "vtr::when_all is awaited from a coroutine whose promise derives first "
                  "from vtr::async_frame (vtr/coro/async_frame.hpp)");
    return start(parent);
  }
  void await_resume() {
    if (state_.failure) [[unlikely]]
      rethrow_kept(state_.failure);
  }

private:
  bool start(std::coroutine_handle<> parent) noexcept {
    if (state_.parent)
      vtr::panic("when_all: awaited a second time");
    // One more than tasks, so that one that ends at once cannot resume the parent while the
    // others are still to be started.
    state_.remaining = tasks_.size() + 1;
    state_.parent = parent;
    for (task<T>& each : tasks_)
      if (row_note::promise_type* const note = note_in(each))
        note->place = &each;
    for (task<T>& each : tasks_) {
      row_note::promise_type* const note = note_in(each);
      if (note == nullptr) [[unlikely]]
        vtr::panic("when_all: a task of the span was moved away while it is waited for");
      note->work.resume();
    }
    return --state_.remaining != 0;
  }

  unsigned char* link() noexcept {
    return reinterpret_cast<unsigned char*>(&state_) + async_join_tag;
  }
  // The frame of this row that lies in the place. None when its task has ended, also when the
  // span's owner has put another task there since: no such one continues in this row's link.
  row_note::promise_type* note_in(const task<T>& place) noexcept {
    if (!place.valid())
      return nullptr;
    auto& note = row_note::handle_type::from_address(place.handle().address()).promise();
    return note.join == link() ? &note : nullptr;
  }

  join_state state_{{0, {}}, {}};
  std::span<task<T>> tasks_;
};

inline constexpr auto returns_nothing = [](std::size_t) { return keep_only{}; };

} // namespace detail

// Await it at once, and once. It takes the tasks out of the span, whose room has to outlive the
// wait. Leave the places alone while it lasts: a task that is given up or moved to another
// variable then ends the program, and one that is awaited there breaks it unsaid.
// Destroying the coroutine that awaits destroys those that have not ended, the last one first;
// none of them may do it.
// Throws: the first exception a task let escape, once all have finished; out_of_space when a
// frame around a task is refused: then no task has run, and all are still in the span.
template <std::size_t N>
detail::when_all_row<void> when_all(std::span<task<void>, N> tasks) {
  return detail::when_all_row<void>(tasks, detail::returns_nothing);
}
// The same, with the frames around the tasks from `frames`, as a coroutine's (frame.hpp).
template <class Frames, std::size_t N>
detail::when_all_row<void> when_all(std::allocator_arg_t given, Frames& frames,
                                    std::span<task<void>, N> tasks) {
  return detail::when_all_row<void>(tasks, detail::returns_nothing, given, frames);
}

#if __STDC_HOSTED__
namespace detail {
// Puts what a task returned in its place, or keeps its failure.
template <class T>
struct place_in_row {
  std::optional<T>* place;
  void operator()(join_state& all, task_promise<T>& left) const noexcept {
    if (left.failure) [[unlikely]]
      all.keep(left.failure);
    else
      place->emplace(left.take());
  }
};

// A row that owns its tasks, and gives their results.
template <class T, class A>
class [[nodiscard("co_await it: no task has run")]] when_all_vector {
  template <class E>
  using vector_of = std::vector<E, typename std::allocator_traits<A>::template rebind_alloc<E>>;

public:
  template <class... Front>
  explicit when_all_vector(std::vector<task<T>, A>&& given, Front&... front)
      : tasks_(std::move(given)),
        places_(tasks_.size(),
                typename vector_of<std::optional<T>>::allocator_type(tasks_.get_allocator())),
        results_(typename vector_of<T>::allocator_type(tasks_.get_allocator())),
        row_(tasks_, sinks(), front...) {}

  bool await_ready() noexcept { return row_.await_ready(); }
  template <class P>
  [[gnu::always_inline]] bool await_suspend(std::coroutine_handle<P> parent) noexcept {
    return row_.await_suspend(parent);
  }
  vector_of<T> await_resume() {
    row_.await_resume();
    for (std::optional<T>& each : places_)
      results_.push_back(std::move(*each));
    return std::move(results_);
  }

private:
  // Where the i-th result goes. All room is there before any task has run, so that no result is
  // lost for want of memory.
  auto sinks() {
    results_.reserve(tasks_.size());
    return [this](std::size_t i) { return place_in_row<T>{&places_[i]}; };
  }

  std::vector<task<T>, A> tasks_;
  vector_of<std::optional<T>> places_;
  vector_of<T> results_;
  when_all_row<T> row_; // last: its tasks write into the places
};
template <class A>
class [[nodiscard("co_await it: no task has run")]] when_all_vector<void, A> {
public:
  template <class... Front>
  explicit when_all_vector(std::vector<task<void>, A>&& given, Front&... front)
      : tasks_(std::move(given)), row_(tasks_, returns_nothing, front...) {}

  bool await_ready() noexcept { return row_.await_ready(); }
  template <class P>
  [[gnu::always_inline]] bool await_suspend(std::coroutine_handle<P> parent) noexcept {
    return row_.await_suspend(parent);
  }
  void await_resume() { row_.await_resume(); }

private:
  std::vector<task<void>, A> tasks_;
  when_all_row<void> row_; // last: its tasks lie in the vector
};
} // namespace detail

// The same with the tasks given away, and with what each returned, in their order.
// Throws: as with a span, and what the vector's allocator throws when the results find no
// room: then no task has run either. In both cases all of them are gone.
template <class T, class A>
detail::when_all_vector<T, A> when_all(std::vector<task<T>, A> tasks) {
  return detail::when_all_vector<T, A>(std::move(tasks));
}
template <class Frames, class T, class A>
detail::when_all_vector<T, A> when_all(std::allocator_arg_t given, Frames& frames,
                                       std::vector<task<T>, A> tasks) {
  return detail::when_all_vector<T, A>(std::move(tasks), given, frames);
}
#endif

} // namespace vtr
