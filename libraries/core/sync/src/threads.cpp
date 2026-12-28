// The threads behind sync::mailbox and sync::workers (vtr/sync/detail/threads.hpp).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <exception>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/sync/detail/threads.hpp>

namespace vtr::sync::detail {

// What a thread of ours does now, for whoever wants it to stop.
struct work {
  std::mutex lock;
  std::atomic<bool> asked{false};
  // Under the lock: what waits in that work, and how it is woken.
  void* waits = nullptr;
  void (*wake)(void*) noexcept = nullptr;

  void ask() noexcept {
    const std::scoped_lock hold(lock);
    asked.store(true, std::memory_order_release);
    if (wake != nullptr)
      wake(waits);
  }
};

// One thread, from its start until it is joined.
struct helper {
  work mine;
  void (*body)(void*) noexcept;
  void* with;
  helper* next = nullptr; // the group's
  std::mutex lock;
  std::condition_variable ended;
  bool over = false; // under the lock: the thread does nothing more
  std::thread thread;

  helper(void (*what)(void*) noexcept, void* argument) noexcept : body(what), with(argument) {}
  [[nodiscard]] bool is_over() noexcept {
    const std::scoped_lock hold(lock);
    return over;
  }
};

namespace {

constinit thread_local helper* this_helper = nullptr; // null on a thread that is not ours

void to_standard_error(const char* line) noexcept { (void)std::fputs(line, stderr); }

// Between its making and its end, the calling thread takes no signal: a thread that is made
// meanwhile never does. Handlers then run on the program's own threads, and a library that
// blocks in poll() on ours is not interrupted. Those of a fault stay with who made it.
class no_signals {
public:
#if defined(__unix__) || defined(__APPLE__)
  no_signals() noexcept {
    sigset_t most;
    sigfillset(&most);
    for (const int fault : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGTRAP, SIGABRT})
      sigdelset(&most, fault);
    pthread_sigmask(SIG_SETMASK, &most, &before_);
  }
  ~no_signals() { pthread_sigmask(SIG_SETMASK, &before_, nullptr); }

private:
  sigset_t before_;
#else
  no_signals() noexcept = default;
  ~no_signals() {} // NOLINT(modernize-use-equals-default): so that no warning calls it unused
#endif
public:
  no_signals(const no_signals&) = delete;
  no_signals& operator=(const no_signals&) = delete;
};

void run_helper(helper* self) noexcept {
  this_helper = self;
  self->body(self->with);
  const std::scoped_lock hold(self->lock);
  self->over = true;
  self->ended.notify_all();
}

std::chrono::nanoseconds patience() noexcept {
  return std::chrono::nanoseconds(when_standing_still().after.ns);
}
void say_standing(const char* who, const char* what, place made) noexcept {
  char line[512];
  (void)std::snprintf(line, sizeof line,
                      "vtr: %s %s (%s:%u) waits for a thread that is still at work, %.1f seconds "
                      "now, and the loop stands still meanwhile\n",
                      who, what, made.file, made.line,
                      static_cast<double>(when_standing_still().after.ns) / 1e9);
  when_standing_still().say(line);
}

} // namespace

const void* this_thread() noexcept {
  static constinit thread_local char here = 0;
  return &here;
}

standing_still& when_standing_still() noexcept {
  static constinit standing_still how{time::seconds(3), &to_standard_error};
  return how;
}

void say_unread(const std::exception_ptr& failure, place made) noexcept {
  char line[512];
  const auto write = [&](const char* what) noexcept {
    (void)std::snprintf(line, sizeof line,
                        "vtr: a thread of sync::mailbox (%s:%u) threw \"%.200s\", and nobody "
                        "received it\n",
                        made.file, made.line, what);
  };
  try {
    std::rethrow_exception(failure);
  } catch (const std::exception& thrown) {
    write(thrown.what());
  } catch (...) {
    write("something that is no std::exception");
  }
  when_standing_still().say(line);
}

wait_in_work::wait_in_work(void* on, void (*wake)(void*) noexcept) noexcept
    : in_(this_helper == nullptr ? nullptr : &this_helper->mine) {
  if (in_ == nullptr)
    return;
  const std::scoped_lock hold(in_->lock);
  in_->waits = on;
  in_->wake = wake;
}
wait_in_work::~wait_in_work() {
  if (in_ == nullptr)
    return;
  const std::scoped_lock hold(in_->lock);
  in_->wake = nullptr;
}
bool wait_in_work::asked_to_stop() const noexcept {
  return in_ != nullptr && in_->asked.load(std::memory_order_acquire);
}

// --- thread_group -----------------------------------------------------------------------------

void thread_group::start(void (*body)(void*) noexcept, void* with) {
  for (helper** at = &first_; *at != nullptr;) { // those that are over, without waiting
    helper* one = *at;
    if (!one->is_over()) {
      at = &one->next;
      continue;
    }
    *at = one->next;
    one->thread.join();
    delete one;
  }
  auto* made = new helper(body, with);
  try {
    const no_signals none;
    made->thread = std::thread(&run_helper, made);
  } catch (const std::system_error&) {
    delete made;
    vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  } catch (...) {
    delete made;
    throw;
  }
  made->next = std::exchange(first_, made);
}

void thread_group::end(const char* what, place made) noexcept {
  for (helper* one = first_; one != nullptr; one = one->next)
    one->mine.ask();
  const auto until = std::chrono::steady_clock::now() + patience();
  bool said = false;
  while (first_ != nullptr) {
    helper* one = std::exchange(first_, first_->next);
    if (!said) {
      std::unique_lock hold(one->lock);
      if (!one->ended.wait_until(hold, until, [one] { return one->over; })) {
        said = true;
        say_standing("the end of", what, made);
      }
    }
    one->thread.join();
    delete one;
  }
}

// --- crew -------------------------------------------------------------------------------------

namespace {
// Jobs, first in, first out.
struct line {
  job* first = nullptr;
  job** last = &first;

  void push(job& one) noexcept {
    one.next = nullptr;
    *last = &one;
    last = &one.next;
  }
  job* pop() noexcept {
    job* one = first;
    if (one != nullptr && (first = one->next) == nullptr)
      last = &first;
    return one;
  }
  void erase(const job& one) noexcept {
    job** at = &first;
    while (*at != &one)
      at = &(*at)->next;
    *at = one.next;
    if (last == &one.next)
      last = at;
  }
};
} // namespace

// What the threads and the loop share.
struct crew::shared {
  shared(listener& whom, place where) noexcept : ear(&whom), made(where) {}
  shared(const shared&) = delete;
  shared& operator=(const shared&) = delete;

  listener* ear;
  place made;
  std::atomic<bool> never{false}; // what a job on the loop looks at
  thread_group threads;           // the loop's own
  std::mutex lock;
  // Under the lock.
  std::condition_variable more;  // there is a job, or the crew goes
  std::condition_variable ended; // the job that the loop stands still for is over
  line todo;
  line done; // and the loop has not heard of it
  bool closing = false;
  bool awaited = false; // the loop stands still for a job
};

crew::crew(exec::executor& ex, int threads, listener& ear, place made)
    : ex_(&ex), shared_(new shared(ear, made)) {
  if (ear.without_threads())
    return;
  try {
    for (int i = 0; i < std::max(threads, 1); ++i)
      shared_->threads.start(&serve, shared_);
  } catch (...) {
    end_threads();
    delete shared_;
    throw;
  }
}

void crew::end_threads() noexcept {
  {
    const std::scoped_lock hold(shared_->lock);
    shared_->closing = true;
  }
  shared_->more.notify_all();
  shared_->threads.end("sync::workers", shared_->made);
}

crew::~crew() {
  if (waiting_ != 0)
    vtr::panic("sync::workers is destroyed while a task waits for a job");
  end_threads();
  while (job* left = shared_->done.pop()) // the threads are gone: no lock
    left->drop(*left);
  delete shared_;
}

void crew::serve(void* with) noexcept {
  shared& all = *static_cast<shared*>(with);
  work& mine = this_helper->mine;
  std::unique_lock hold(all.lock);
  for (;;) {
    job* one = all.todo.pop();
    if (one == nullptr) {
      if (all.closing)
        return;
      all.more.wait(hold);
      continue;
    }
    // Under the lock, as whoever asks a job to stop: he asks this one, not the last.
    mine.asked.store(false, std::memory_order_relaxed);
    one->asked = &mine.asked;
    one->on = this_helper;
    one->at = job::state::running;
    hold.unlock();
    one->call(*one);
    hold.lock();
    const bool first = all.done.first == nullptr;
    one->at = job::state::done;
    all.done.push(*one);
    if (all.awaited)
      all.ended.notify_all();
    if (first) { // the loop takes them all when it hears one ring
      hold.unlock();
      all.ear->ring();
      hold.lock();
    }
  }
}

void crew::add(job& given) noexcept {
  ++waiting_;
  {
    const std::scoped_lock hold(shared_->lock);
    given.at = job::state::queued;
    shared_->todo.push(given);
  }
  if (shared_->ear->without_threads())
    shared_->ear->ring();
  else
    shared_->more.notify_one();
}

void crew::forget(job& given) noexcept {
  (given.at == job::state::queued ? shared_->todo : shared_->done).erase(given);
  given.at = job::state::ours;
  --waiting_;
}

bool crew::stop(job& given) noexcept {
  const std::scoped_lock hold(shared_->lock);
  if (given.at == job::state::running)
    given.on->mine.ask();
  if (given.at != job::state::queued)
    return false;
  forget(given);
  ex_->post(*given.wakes);
  return true;
}

void crew::take_back(job& given) noexcept {
  std::unique_lock hold(shared_->lock);
  if (given.at == job::state::running) {
    given.on->mine.ask();
    shared_->awaited = true;
    const auto over = [&given] { return given.at == job::state::done; };
    if (!shared_->ended.wait_for(hold, patience(), over)) {
      hold.unlock();
      say_standing("the end of a task whose job runs in", "sync::workers", shared_->made);
      hold.lock();
      shared_->ended.wait(hold, over);
    }
    shared_->awaited = false;
  }
  if (given.at != job::state::ours)
    forget(given);
  else if (given.wakes->queued())
    ex_->unpost(*given.wakes);
}

bool crew::leave(job& given) noexcept {
  const std::scoped_lock hold(shared_->lock);
  if (given.at == job::state::running) {
    given.left = true;
    given.on->mine.ask();
    --waiting_;
    ++left_;
    return false;
  }
  if (given.at != job::state::ours)
    forget(given);
  return true;
}

void crew::heard() noexcept {
  std::unique_lock hold(shared_->lock);
  if (shared_->ear->without_threads()) {
    while (job* one = shared_->todo.pop()) {
      one->asked = &shared_->never;
      one->at = job::state::running;
      hold.unlock();
      one->call(*one);
      hold.lock();
      one->at = job::state::done;
      shared_->done.push(*one);
    }
  }
  while (job* one = shared_->done.pop()) {
    one->at = job::state::ours;
    if (one->left) {
      --left_;
      hold.unlock(); // what it owns may have a destructor that takes its time
      one->drop(*one);
      hold.lock();
    } else {
      --waiting_;
      ex_->post(*one->wakes);
    }
  }
}

} // namespace vtr::sync::detail
