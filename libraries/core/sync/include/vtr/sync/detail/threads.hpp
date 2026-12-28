// The threads of a mailbox and of workers (decision 0283), whose code is in src/threads.cpp:
// <thread>, <mutex> and their like cost every includer seconds, and a program that starts no
// thread links none of it.
#pragma once

#include <atomic>
#include <cstdint>
#include <exception>
#include <vtr/exec/executor.hpp>
#include <vtr/sync/detail/listener.hpp>
#include <vtr/time/time.hpp>

namespace vtr::sync::detail {

// Where the program made a box or a crew, for the lines that tell about it.
struct place {
  const char* file;
  unsigned line;
  static consteval place here(const char* file = __builtin_FILE(),
                              unsigned line = __builtin_LINE()) noexcept {
    return {file, line};
  }
};

// An address that no other thread has that runs now.
[[nodiscard]] const void* this_thread() noexcept;

// How long an end waits for a thread before it says so, and who gets the line. For tests; read
// on the loop's thread. The usual ones: three seconds, and the standard error.
struct standing_still {
  time::duration after;
  void (*say)(const char* line) noexcept;
};
[[nodiscard]] standing_still& when_standing_still() noexcept;

// Tells of a failure that nobody received before its box went.
void say_unread(const std::exception_ptr& failure, place made) noexcept;
// Tells of a job without a stop that has waited so long for room in the box that was `made`
// there.
void say_no_room(place made) noexcept;

// While it lives, whoever asks the work of this thread to stop also calls `wake(on)`, on his
// own thread. On a thread that a box or a crew made it is that thread's work; elsewhere nobody
// can ask.
class wait_in_work {
public:
  wait_in_work(void* on, void (*wake)(void*) noexcept) noexcept;
  wait_in_work(const wait_in_work&) = delete;
  wait_in_work& operator=(const wait_in_work&) = delete;
  ~wait_in_work();
  [[nodiscard]] bool asked_to_stop() const noexcept;
  // The work is a job of a crew that nobody can ask to stop.
  [[nodiscard]] bool never_asked() const noexcept;

private:
  struct work* in_;
};

// The threads of one box or crew, for the loop's thread. Whoever has one calls end().
class thread_group {
public:
  thread_group() noexcept = default;
  thread_group(const thread_group&) = delete;
  thread_group& operator=(const thread_group&) = delete;

  // Calls `body(with)` on a new thread. Throws: out_of_space (no_space), std::bad_alloc; `body`
  // is not called then.
  void start(void (*body)(void*) noexcept, void* with);
  // Asks the work of each to stop, and waits for them all. `what` was `made` there.
  void end(const char* what, place made) noexcept;

private:
  struct helper* first_ = nullptr; // each owned; those that are over go at the next start
};

// One job of a crew. It lies with whoever waits for it, or on the heap when it owns what it
// uses; then a stop can leave it behind.
struct job {
  enum class state : std::uint8_t {
    ours,    // the loop's: not given yet, or its waiter was woken
    queued,  // in the line
    running, // a thread has it
    done     // over, and the loop has not heard of it
  };
  void (*call)(job&) noexcept = nullptr;
  void (*drop)(job&) noexcept = nullptr;    // frees one that was left behind
  exec::schedule_node* wakes = nullptr;     // who waits for it
  const std::atomic<bool>* asked = nullptr; // the flag for stop_asked, while it runs
  // Under the crew's lock.
  job* next = nullptr;         // in the line, or among those that are over
  struct helper* on = nullptr; // the thread that runs it
  state at = state::ours;
  bool left = false;    // nobody waits any more: it is dropped when it is over
  bool can_stop = true; // its waiter has a stop; set before it is added
};

// The threads that do jobs. On the loop's thread, but for what its threads do.
class crew {
public:
  // `threads` below one is one. Throws: out_of_space, with no thread left.
  crew(exec::executor& ex, int threads, listener& ear, place made);
  crew(const crew&) = delete;
  crew& operator=(const crew&) = delete;
  // Waits for the jobs that were left behind. Panics when a task still waits for one.
  ~crew();

  // Its waiter is posted when it is over.
  void add(job& given) noexcept;
  // Takes a job out of the line: true, and its waiter is posted. One that runs is asked to
  // stop, and false, as when it is over.
  bool stop(job& given) noexcept;
  // The waiter goes away, and the job with it. The loop stands still while it runs.
  void take_back(job& given) noexcept;
  // The same for one that has a `drop`, which is not waited for: false when it runs. It is
  // asked to stop then, and is the crew's.
  bool leave(job& given) noexcept;

  // The executor's, for the waiters.
  void post(exec::schedule_node& waiter) noexcept { ex_->post(waiter); }
  void unpost(exec::schedule_node& waiter) noexcept { ex_->unpost(waiter); }

  // For the listener.
  void heard() noexcept;
  [[nodiscard]] bool can_ring() const noexcept { return waiting_ != 0 || left_ != 0; }

private:
  struct shared;
  // Takes a job that does not run out of whatever it is in. Under the lock.
  void forget(job& given) noexcept;
  void end_threads() noexcept;
  static void serve(void* with) noexcept; // each thread

  exec::executor* ex_;
  shared* shared_;          // its own: what the threads see
  std::size_t waiting_ = 0; // jobs whose waiter was not posted yet
  std::size_t left_ = 0;    // jobs that were left behind and that heard() has not dropped
};

} // namespace vtr::sync::detail
