// Work on another thread, and its answer here (decision 0283): a photo to shrink, a library
// that blocks.
//
//   sync::workers painters(net, 4); // four threads; without a number it is one
//   const web::jpeg small = co_await painters.run([&] { return shrink(large, 200); });
//
// run() gives what the job gave, or throws what it threw, and meanwhile the loop goes on. The
// job may use the variables of the task that waits: they stay until it is over. With one
// thread, jobs run one at a time and in order, as a library needs that is not safe for
// threads. Jobs over the number of threads wait in line, without a limit.
//
// What the job touches is the job's until it is over. A variable that the loop's tasks use
// meanwhile is a data race, as with any thread.
//
//   run(work)                          waits until the job is over, whatever happens
//   run(stop, work)                    a stop takes it out of the line; one that has begun is
//                                      waited for, and may look at a sync::stop_asked
//   run_with_copies(stop, f, args...)  for a time limit: a stop ends the wait at once
//
// A job that sends into a sync::mailbox is given a stop, that of the scope in which its task
// runs: run(scope.token(), work). When the task that receives has failed, nobody makes room
// any more, and only a stop lets such a job go. Without one the program hangs there; after
// three seconds a line on the standard error says so.
//
// A job that runs cannot be ended. When its task or the crew goes, the loop stands still until
// the job is over, and a line on the standard error says so after three seconds.
//
// In a simulation (sim::world) there are no threads: jobs run on the loop, one after the
// other, in no virtual time.
#pragma once

#include <coroutine>
#include <expected>
#include <type_traits>
#include <utility>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/sync/detail/jobs.hpp>
#include <vtr/sync/detail/listener.hpp>
#include <vtr/sync/detail/threads.hpp>

namespace vtr::sync {

// See the top of this file. All of it belongs to the thread of the loop. It allocates when it
// is made; run() allocates nothing, run_with_copies() once.
class workers {
public:
  // `here` outlives the crew: an exec::program or a network. `threads` below one is one.
  // Throws: out_of_space, std::bad_alloc; what the doorbell of its ring or port throws.
  template <class Here>
  explicit workers(Here& here, int threads = 1, detail::place made = detail::place::here())
      : workers(detail::loop_of(here), here, threads, made) {}
  // An executor, and the ring or port that its loop sleeps in.
  template <class Machine>
    requires(std::is_class_v<Machine>)
  workers(exec::executor& ex, Machine& machine, int threads = 1,
          detail::place made = detail::place::here())
      : ear_(ex, machine, {this, &heard, &can_ring}), crew_(ex, threads, ear_, made) {}
  workers(const workers&) = delete;
  workers& operator=(const workers&) = delete;
  // Panics when a task still waits for a job. Waits for the jobs that a stop left behind.
  ~workers() = default;

  template <class Work, bool Stoppable>
  class run_awaiter;
  template <class Job>
  class copies_awaiter;

  // Calls `work()` on one of the threads and gives what it gives. Throws: what it throws.
  template <class Work>
  run_awaiter<Work, false> run(Work work) {
    checked<Work>();
    return {crew_, {}, std::move(work)};
  }
  // The same, with a stop: `canceled` when the job had not begun. One that has begun is waited
  // for, since it uses the variables of the task, and its answer counts: a time limit ends with
  // the job, not before. A job that takes a stop_asked can look and return early. When `work`
  // gives an io::result, that is the answer.
  template <class Work>
  run_awaiter<Work, true> run(io::cancel_token stop, Work work) {
    checked<Work>();
    error_fits<typename detail::job_traits<Work&>::type>();
    return {crew_, stop, std::move(work)};
  }

  // Calls `function(arguments...)`, or `function(stop_asked, arguments...)`, for a time limit:
  //
  //   const auto said = co_await io::within(net.loop(), 5_s, [&](io::cancel_token stop) {
  //     return crew.run_with_copies(stop, ask, question);
  //   });
  //
  // A stop ends the wait at once, with `canceled`, also when the job has begun. The thread
  // then finishes it alone, and what it gives or throws is dropped. So the job must own what
  // it uses: a function, or a lambda that captures nothing, and copies of the arguments, which
  // it gets as rvalues. A pointer among them is the program's to answer for: what it points to
  // outlives the crew.
  //
  // A call that hangs keeps its thread. The number of threads is how many may hang before all
  // others wait in line, and the end of the crew waits for them. Throws: what the function
  // throws; std::bad_alloc.
  template <class Function, class... Given>
  copies_awaiter<detail::own_job<Function, std::decay_t<Given>...>>
  run_with_copies(io::cancel_token stop, Function function, Given&&... arguments) {
    static_assert(detail::takes_nothing_along<Function>,
                  "workers::run_with_copies: the function captures nothing, since a stop leaves "
                  "it behind. Pass what it uses as arguments, which are copied");
    static_assert(!(detail::only_points<Given> || ...),
                  "workers::run_with_copies: a string_view, a span and a std::ref only point to "
                  "what may be gone when a stop left the job behind. Pass a std::string, a "
                  "std::vector or the object itself");
    static_assert(!(detail::is_array<Given> || ...),
                  "workers::run_with_copies: of an array, a text in quotes too, only the address "
                  "would be copied. Pass a std::array, a std::vector or a std::string");
    static_assert(!(detail::points_to_text<Given> || ...),
                  "workers::run_with_copies: a pointer to text, as from c_str(), points to what "
                  "may be gone when a stop left the job behind. Pass a std::string, and call "
                  "c_str() in the function");
    static_assert(!(detail::of_the_loop<std::decay_t<Given>> || ...),
                  "workers::run_with_copies: a task, a cancel_token and an executor belong to the "
                  "loop. For a stop, let the function take a sync::stop_asked first");
    using job = detail::own_job<Function, std::decay_t<Given>...>;
    static_assert(job::traits::calls,
                  "workers::run_with_copies: the function cannot be called with copies of these "
                  "arguments. It takes them by value or as const&");
    error_fits<typename job::given>();
    return {crew_, stop, new job(std::move(function), std::forward<Given>(arguments)...)};
  }

private:
  template <class Work>
  static consteval void checked() {
    static_assert(detail::job_traits<Work&>::calls,
                  "workers::run takes something to call: run([&] { return shrink(photo); })");
  }
  template <class Given>
  static consteval void error_fits() {
    static_assert(!detail::own_error<Given>,
                  "sync::workers: this job gives a std::expected with an error of its own, and a "
                  "stop gives an io::error, so that the answer would hold one expected in another. "
                  "Let the job throw, or give an io::result");
  }
  static void heard(void* me) noexcept { static_cast<workers*>(me)->crew_.heard(); }
  static bool can_ring(void* me) noexcept { return static_cast<workers*>(me)->crew_.can_ring(); }

  detail::listener ear_; // before the threads, which ring it
  detail::crew crew_;
};

// A run(), in the frame of the task that waits.
template <class Work, bool Stoppable>
class [[nodiscard]] workers::run_awaiter : io::cancel_registration, detail::job {
  using traits = detail::job_traits<Work&>;
  using given = typename traits::type;
  using answer = typename std::conditional_t<Stoppable, detail::stoppable<given>,
                                             std::type_identity<given>>::type;

public:
  run_awaiter(detail::crew& crew, io::cancel_token stop, Work&& work)
      : crew_(&crew), work_(std::move(work)), stop_(stop) {}
  run_awaiter(const run_awaiter&) = delete;
  run_awaiter& operator=(const run_awaiter&) = delete;
  ~run_awaiter() {
    if (added_)
      crew_->take_back(*this);
  }
  bool await_ready() noexcept { return canceled_ = stop_.requested(); }
  void await_suspend(std::coroutine_handle<> waiter) noexcept {
    node_.handle = waiter;
    this->wakes = &node_;
    this->can_stop = stop_.can_be_canceled();
    this->call = [](detail::job& mine) noexcept {
      auto& self = static_cast<run_awaiter&>(mine);
      self.outcome_.fill([&self] {
        if constexpr (traits::looks)
          return self.work_(stop_asked(*self.asked));
        else
          return self.work_();
      });
    };
    added_ = true;
    crew_->add(*this);
    stop_.register_callback(*this, &stopped);
  }
  answer await_resume() {
    this->unregister();
    added_ = false;
    if constexpr (Stoppable)
      if (canceled_)
        return std::unexpected(io::error::canceled);
    return outcome_.template take<answer>();
  }

private:
  static void stopped(io::cancel_registration* registered) noexcept {
    auto& self = *static_cast<run_awaiter*>(registered);
    if (self.crew_->stop(self))
      self.canceled_ = true;
  }
  detail::crew* crew_;
  Work work_;
  io::cancel_token stop_;
  exec::schedule_node node_{};
  detail::outcome_of<given> outcome_{};
  bool canceled_ = false; // it never began
  bool added_ = false;    // the crew has it, or has posted node_
};

// A run_with_copies(), in the frame of the task that waits.
template <class Job>
class [[nodiscard]] workers::copies_awaiter : io::cancel_registration {
  using answer = typename detail::stoppable<typename Job::given>::type;

public:
  copies_awaiter(detail::crew& crew, io::cancel_token stop, Job* job) noexcept
      : crew_(&crew), job_(job), stop_(stop) {}
  copies_awaiter(const copies_awaiter&) = delete;
  copies_awaiter& operator=(const copies_awaiter&) = delete;
  ~copies_awaiter() {
    if (added_)
      leave();
    if (node_.queued())
      crew_->unpost(node_);
    delete job_;
  }
  bool await_ready() noexcept { return canceled_ = stop_.requested(); }
  void await_suspend(std::coroutine_handle<> waiter) noexcept {
    node_.handle = waiter;
    job_->wakes = &node_;
    added_ = true;
    crew_->add(*job_);
    stop_.register_callback(*this, &stopped);
  }
  answer await_resume() {
    this->unregister();
    added_ = false;
    if (canceled_)
      return std::unexpected(io::error::canceled);
    return job_->outcome.template take<answer>();
  }

private:
  static void stopped(io::cancel_registration* registered) noexcept {
    auto& self = *static_cast<copies_awaiter*>(registered);
    if (self.node_.queued()) // it is over, and its answer comes
      return;
    self.leave();
    self.canceled_ = true;
    self.crew_->post(self.node_);
  }
  // The crew no longer knows of this waiter.
  void leave() noexcept {
    if (!crew_->leave(*job_))
      job_ = nullptr;
    added_ = false;
  }
  detail::crew* crew_;
  Job* job_; // its own; null once it was left to the crew
  io::cancel_token stop_;
  exec::schedule_node node_{};
  bool canceled_ = false;
  bool added_ = false; // the crew has the job, or has posted node_
};

} // namespace vtr::sync
