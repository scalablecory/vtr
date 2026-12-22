// Exceptions across co_await (decision 0096 item 5): a task stores what its body lets
// escape and its await rethrows it; when_all keeps the first child's; a detached task's
// goes to its hook or panics with its name.
#include <cstdio>
#include <cstring>
#include <exception>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/testing/testing.hpp>

namespace {

// An exception type that counts its live objects, so a test sees each one released.
struct boom {
  explicit boom(int c) noexcept : code(c) { ++live; }
  boom(const boom& o) noexcept : code(o.code) { ++live; }
  ~boom() { --live; }
  int code;
  static inline int live = 0;
};

// Counts the frames whose locals were destroyed, on return or in unwinding.
struct frame_guard {
  int* count;
  ~frame_guard() { ++*count; }
};

// A chain of `depth` awaits over a leaf that returns 1 or throws boom{depth}.
vtr::task<int> chain(int depth, bool fail, int* unwound) {
  const frame_guard guard{unwound};
  if (depth == 0) {
    if (fail)
      throw boom{42};
    co_return 1;
  }
  const int below = co_await chain(depth - 1, fail, unwound);
  co_return below + 1;
}

vtr::task<void> catches(int depth, int* caught_code, int* result, int* unwound) {
  try {
    *result = co_await chain(depth, true, unwound);
  } catch (const boom& e) {
    *caught_code = e.code;
  }
  // The handler has ended: the next await on the same frame returns a value.
  *result = co_await chain(depth, false, unwound);
}

// A manual event, so a test suspends and resumes a task without an executor.
struct manual_event {
  std::coroutine_handle<> waiter;
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { waiter = h; }
  void await_resume() noexcept {}
  void fire() { std::exchange(waiter, {}).resume(); }
};

vtr::task<void> throws_now(int code) {
  throw boom{code};
  co_return;
}

vtr::task<void> returns() { co_return; }

vtr::task<void> throws_after(manual_event& e, int code, bool* ended) {
  co_await e;
  *ended = true;
  throw boom{code};
}

vtr::task<void> finishes_after(manual_event& e, bool* ended) {
  co_await e;
  *ended = true;
}

vtr::task<void> joins(vtr::task<void> a, vtr::task<void> b, int* caught_code, bool* resumed) {
  try {
    co_await vtr::when_all(std::move(a), std::move(b));
  } catch (const boom& e) {
    *caught_code = e.code;
  }
  *resumed = true;
}

struct recording_hook : vtr::detached_hook {
  int failures = 0;
  int code = 0;
  bool done = false;
  bool failure_before_done = false;
};

void hook_failure(vtr::detached_hook* self, std::exception_ptr failure) noexcept {
  auto* h = static_cast<recording_hook*>(self);
  ++h->failures;
  h->failure_before_done = !h->done;
  try {
    std::rethrow_exception(failure);
  } catch (const boom& e) {
    h->code = e.code;
  }
}

void hook_done(vtr::detached_hook* self) noexcept {
  static_cast<recording_hook*>(self)->done = true;
}

// Runs `f` in a child process with its stderr captured; the text it wrote and whether it
// ended other than by a clean exit (a panic).
template <class F>
std::pair<bool, std::string> dies_with(F f) {
  int fds[2];
  REQUIRE(::pipe(fds) == 0);
  const ::pid_t pid = ::fork();
  if (pid == 0) {
    ::dup2(fds[1], 2);
    ::close(fds[0]);
    f();
    vtr::testing::exit_child(0);
  }
  ::close(fds[1]);
  std::string text;
  char buf[256];
  for (::ssize_t n; (n = ::read(fds[0], buf, sizeof buf)) > 0;)
    text.append(buf, static_cast<std::size_t>(n));
  ::close(fds[0]);
  int status = 0;
  ::waitpid(pid, &status, 0);
  return {!(WIFEXITED(status) && WEXITSTATUS(status) == 0), text};
}

// A coroutine with its frame from `frames`; `*ran` set when its body runs.
vtr::task<int> framed(std::allocator_arg_t, vtr::testing::counting_frames&, bool* ran) {
  *ran = true;
  co_return 5;
}
vtr::task<int> make_framed(vtr::testing::counting_frames& frames, bool* ran) {
  return framed(std::allocator_arg, frames, ran);
}
// Called through a volatile pointer, so the compiler keeps the throwing call and its catch.
vtr::task<int> (*volatile make_framed_ptr)(vtr::testing::counting_frames&, bool*) = &make_framed;

vtr::task<void> awaits_int(vtr::task<int> t, int* out) { *out = co_await std::move(t); }

} // namespace

TEST_CASE("coro: a frame its allocator refuses throws out_of_space from the call, before the "
          "body runs, and the next call is served") {
  vtr::testing::counting_frames frames;
  frames.refusals = 1;
  bool ran = false;
  bool thrown = false;
  try {
    (void)make_framed_ptr(frames, &ran);
  } catch (const vtr::out_of_space& e) {
    thrown = e.is(vtr::errc::no_space);
  }
  CHECK(thrown);
  CHECK(!ran);
  CHECK_EQ(frames.refused, 1u);
  CHECK_EQ(frames.in_use(), 0u);
  int out = 0;
  vtr::start_detached(awaits_int(make_framed_ptr(frames, &ran), &out));
  CHECK_EQ(out, 5);
  CHECK(ran);
  CHECK_EQ(frames.allocations, 1u);
  CHECK_EQ(frames.in_use(), 0u);
}

TEST_CASE("coro: an exception crosses a chain of eight awaits to the caller's catch") {
  int code = 0;
  int result = 0;
  int unwound = 0;
  vtr::start_detached(catches(8, &code, &result, &unwound));
  CHECK_EQ(code, 42);
  CHECK_EQ(result, 9);      // the second, non-throwing chain: 1 + 8
  CHECK_EQ(unwound, 2 * 9); // every frame of both chains destroyed its locals
  CHECK_EQ(boom::live, 0);  // the exception was released when its handler ended
}

TEST_CASE("coro: a task destroyed with an exception stored releases it") {
  {
    auto t = throws_now(5);
    t.handle().resume(); // run by hand, never awaited: the exception stays in the promise
    CHECK(t.done());
    CHECK(t.handle().promise().failure != nullptr);
    CHECK_EQ(boom::live, 1);
  }
  CHECK_EQ(boom::live, 0);
}

TEST_CASE("coro: when_all waits for every child, then rethrows the first exception") {
  manual_event first;
  manual_event second;
  bool first_ended = false;
  bool second_ended = false;
  bool resumed = false;
  int code = 0;
  vtr::start_detached(joins(throws_after(first, 1, &first_ended),
                            throws_after(second, 2, &second_ended), &code, &resumed));
  first.fire(); // throws; the second still runs, so the parent waits
  CHECK(first_ended);
  CHECK(!resumed);
  CHECK_EQ(boom::live, 1);
  second.fire(); // throws too: dropped, and the parent rethrows the first
  CHECK(second_ended);
  CHECK(resumed);
  CHECK_EQ(code, 1);
  CHECK_EQ(boom::live, 0);
}

TEST_CASE("coro: when_all rethrows a child's exception thrown before the others finish") {
  manual_event later;
  bool later_ended = false;
  bool resumed = false;
  int code = 0;
  vtr::start_detached(joins(throws_now(3), finishes_after(later, &later_ended), &code, &resumed));
  CHECK(!resumed); // the second child is still suspended
  later.fire();
  CHECK(later_ended);
  CHECK(resumed);
  CHECK_EQ(code, 3);
  CHECK_EQ(boom::live, 0);
}

TEST_CASE("coro: a detached task's exception goes to its hook, before on_done") {
  recording_hook h;
  h.on_done = &hook_done;
  h.on_failure = &hook_failure;
  vtr::start_detached(throws_now(7), &h);
  CHECK_EQ(h.failures, 1);
  CHECK_EQ(h.code, 7);
  CHECK(h.failure_before_done);
  CHECK(h.done);
  CHECK_EQ(boom::live, 0);
}

TEST_CASE("coro: an exception escaping a detached task with no hook panics, naming it") {
  const auto [died, text] =
      dies_with([] { vtr::start_detached(throws_now(9), nullptr, "worker"); });
  CHECK(died);
  CHECK(text.find("exception escaped the detached task worker") != std::string::npos);
  CHECK(text.find("boom") != std::string::npos); // the type's (mangled) name
  const auto [died_unnamed, unnamed] = dies_with([] {
    recording_hook h; // on_done only: no on_failure, so it panics too
    h.on_done = &hook_done;
    vtr::start_detached(throws_now(9), &h);
  });
  CHECK(died_unnamed);
  CHECK(unnamed.find("exception escaped the detached task (unnamed)") != std::string::npos);
  const auto [died_clean, clean] =
      dies_with([] { vtr::start_detached(returns(), nullptr, "worker"); });
  CHECK(!died_clean);
  CHECK(clean.empty());
}
