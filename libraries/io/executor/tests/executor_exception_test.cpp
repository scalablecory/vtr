// Exceptions and the executor (decision 0096 items 5, 6 and 16): a task_scope keeps its
// first child's exception, cancels the others, joins them all and rethrows it; when_any
// ends the race on a throw; a spawned or run task's escaping exception panics with its
// name; cancellation stays a value through a chain of awaits.
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

using namespace vtr;
using namespace vtr::time;

namespace {
struct env {
  sim::world world{1};
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
};

// An exception type that counts its live objects, so a test sees each one released.
struct boom {
  explicit boom(int c) noexcept : code(c) { ++live; }
  boom(const boom& o) noexcept : code(o.code) { ++live; }
  ~boom() { --live; }
  int code;
  static inline int live = 0;
};

// What one child saw: when it ended and how its sleep ended.
struct child_log {
  instant ended{};
  bool canceled = false;
};

task<void> throws_after(exec::executor& ex, duration d, int code, child_log* log) {
  co_await ex.sleep_for(d);
  log->ended = ex.now();
  throw boom{code};
}

// Sleeps on the scope's token; throws `code` (when non-zero) after the sleep ends.
task<void> sleeps_on(exec::executor& ex, duration d, io::cancel_token token, int code,
                     child_log* log) {
  const io::result<void> r = co_await ex.sleep_for(d, token);
  log->canceled = !r && r.error() == io::error::canceled;
  log->ended = ex.now();
  if (code != 0)
    throw boom{code};
}

struct scope_result {
  int caught = 0;
  instant joined{};
  std::size_t dropped = 0;
  std::size_t live_after = 99;
};

task<void> scope_main(exec::executor& ex, child_log* logs, scope_result* out) {
  exec::task_scope scope(ex);
  scope.spawn(throws_after(ex, milliseconds(10), 1, &logs[0]));
  scope.spawn(sleeps_on(ex, seconds(1), scope.token(), 2, &logs[1])); // canceled, then throws
  scope.spawn(sleeps_on(ex, milliseconds(30), {}, 0, &logs[2]));      // no token: runs on
  try {
    co_await scope.join();
  } catch (const boom& e) {
    out->caught = e.code;
  }
  out->joined = ex.now();
  out->dropped = scope.failures_dropped();
  out->live_after = scope.live();
}

task<void> scope_again(exec::executor& ex, bool* joined_clean) {
  exec::task_scope scope(ex);
  child_log log;
  scope.spawn(throws_after(ex, milliseconds(1), 4, &log));
  try {
    co_await scope.join();
  } catch (const boom&) {
  }
  scope.spawn(sleeps_on(ex, milliseconds(1), {}, 0, &log));
  co_await scope.join(); // the first exception was taken: this join returns
  *joined_clean = true;
}

task<void> race_main(exec::executor& ex, child_log* logs, int* caught, std::size_t* winner) {
  io::cancel_source src;
  try {
    *winner = co_await exec::when_any(src, sleeps_on(ex, seconds(1), src.token(), 0, &logs[0]),
                                      throws_after(ex, milliseconds(5), 6, &logs[1]));
  } catch (const boom& e) {
    *caught = e.code;
  }
}

// Three frames over a sleep a deadline cancels: the result comes back as a value.
task<io::result<void>> chain_leaf(exec::executor& ex, io::cancel_token token) {
  co_return co_await ex.sleep_for(seconds(1), token);
}
task<io::result<void>> chain_middle(exec::executor& ex, io::cancel_token token) {
  co_return co_await chain_leaf(ex, token);
}
task<void> chain_top(exec::executor& ex, io::result<void>* out) {
  io::cancel_source src;
  const exec::executor::deadline d(ex, src, ex.now() + milliseconds(7));
  *out = co_await chain_middle(ex, src.token());
}

task<void> throws_now(int code) {
  throw boom{code};
  co_return;
}

task<void> spawns_thrower(exec::executor& ex) {
  ex.spawn(throws_now(8), "listener");
  co_return;
}

// The loop and its entries are `noexcept` (decision 0096 item 6), so they carry no
// landing pad: one ending in _Unwind_Resume linked the whole unwinder into every image.
static_assert(noexcept(exec::run(std::declval<exec::executor&>(), std::declval<task<void>>(),
                                 std::declval<sim::world&>())));
static_assert(noexcept(exec::drain(std::declval<exec::executor&>(), std::declval<sim::world&>())));
static_assert(noexcept(exec::event_loop(
    std::declval<exec::executor&>(), [] { return true; }, std::declval<sim::world&>())));
static_assert(noexcept(vtr::start_detached(std::declval<task<void>>())));
static_assert(noexcept(std::declval<exec::executor&>().spawn(std::declval<task<void>>())));

// Runs `f` in a child process with its stderr captured; whether it ended other than by a
// clean exit (a panic), and the text it wrote.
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
} // namespace

TEST_CASE("executor: a task_scope cancels the others when a child throws, joins all, rethrows the "
          "first") {
  env e;
  child_log logs[3];
  scope_result r;
  exec::run(e.ex, scope_main(e.ex, logs, &r), e.world);
  CHECK_EQ(r.caught, 1);
  CHECK(logs[0].ended == instant{milliseconds(10).ns});
  CHECK(logs[1].canceled); // the token was requested by the first failure
  CHECK(logs[1].ended == instant{milliseconds(10).ns});
  CHECK(!logs[2].canceled);
  CHECK(logs[2].ended == instant{milliseconds(30).ns});
  CHECK(r.joined == instant{milliseconds(30).ns}); // after every child ended
  CHECK_EQ(r.dropped, 1u);                         // the second child's exception
  CHECK_EQ(r.live_after, 0u);
  CHECK_EQ(boom::live, 0);
}

TEST_CASE("executor: a task_scope's join rethrows a failure once; the next join returns") {
  env e;
  bool joined_clean = false;
  exec::run(e.ex, scope_again(e.ex, &joined_clean), e.world);
  CHECK(joined_clean);
  CHECK_EQ(boom::live, 0);
}

TEST_CASE("executor: when_any ends the race on a throw and rethrows it after all finished") {
  env e;
  child_log logs[2];
  int caught = 0;
  std::size_t winner = 99;
  exec::run(e.ex, race_main(e.ex, logs, &caught, &winner), e.world);
  CHECK_EQ(caught, 6);
  CHECK_EQ(winner, 99u); // no index: the race threw
  CHECK(logs[0].canceled);
  CHECK(logs[0].ended == instant{milliseconds(5).ns});
  CHECK_EQ(boom::live, 0);
}

TEST_CASE("executor: cancellation stays a value through a chain of awaits") {
  env e;
  io::result<void> r;
  exec::run(e.ex, chain_top(e.ex, &r), e.world);
  CHECK(!r && r.error() == io::error::canceled);
  CHECK(e.world.now() == instant{milliseconds(7).ns});
}

TEST_CASE("executor: an exception escaping a spawned task panics, naming the task") {
  const auto [died, text] = dies_with([] {
    env e;
    exec::run(e.ex, spawns_thrower(e.ex), e.world);
  });
  CHECK(died);
  CHECK(text.find("exception escaped the detached task listener") != std::string::npos);
  CHECK(text.find("boom") != std::string::npos);
}

TEST_CASE("executor: an exception escaping run's task panics, naming exec::run") {
  const auto [died, text] = dies_with([] {
    env e;
    exec::run(e.ex, throws_now(3), e.world);
  });
  CHECK(died);
  CHECK(text.find("exception escaped the detached task exec::run") != std::string::npos);
}
