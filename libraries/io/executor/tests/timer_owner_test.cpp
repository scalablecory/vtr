// A timer is armed and disarmed only by its own executor, on its own core (decision
// 0093). Built with VTR_DEBUG_CHECKS (CMakeLists.txt), the setting under which the
// executor checks that a disarmed timer is in its own heap; a separate binary, so the
// other tests' inline heap code is not compiled two ways in one program.
#ifndef VTR_DEBUG_CHECKS
#error "timer_owner_test is built with VTR_DEBUG_CHECKS"
#endif

#include <sys/wait.h>
#include <unistd.h>
#include <vtr/exec/executor.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
struct env {
  sim::world w{1};
  sim::virtual_clock clock{w};
  exec::executor ex{time::clock_ref(clock)};
};

void ignore(exec::timer*) noexcept {}

// Called right after the step that should panic: a clean exit, before the executors'
// destructors (which would panic on the timers still armed) can mask a missed check.
[[noreturn]] void survived() { vtr::testing::exit_child(0); }

// Runs `f` in a child process; true if it ended other than by a clean exit (a panic).
template <class F>
bool dies(F f) {
  const ::pid_t pid = ::fork();
  if (pid == 0) {
    f();
    vtr::testing::exit_child(0);
  }
  int status = 0;
  ::waitpid(pid, &status, 0);
  return !(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
} // namespace

TEST_CASE("timer owner: disarming another executor's timer panics, root or not") {
  // Executor b erasing a's node would unlink it from a's heap while counting it out of
  // b's: both heaps corrupt. The root is caught in every build; a node below it, which
  // takes the climb to its root, under VTR_DEBUG_CHECKS.
  CHECK(dies([] {
    env a, b;
    exec::timer t;
    t.on_fire = &ignore;
    a.ex.arm(t, a.ex.now() + time::seconds(1)); // t is a's root
    b.ex.disarm(t);                             // panics
    survived();
  }));
  CHECK(dies([] {
    env a, b;
    exec::timer first, later;
    first.on_fire = later.on_fire = &ignore;
    a.ex.arm(first, a.ex.now() + time::seconds(1));
    a.ex.arm(later, a.ex.now() + time::seconds(2)); // a child of a's root
    exec::timer other;
    other.on_fire = &ignore;
    b.ex.arm(other, b.ex.now() + time::seconds(1)); // b has a heap of its own
    b.ex.disarm(later);                             // panics
    survived();
  }));
}

TEST_CASE("timer owner: arming a timer that another executor holds panics") {
  CHECK(dies([] {
    env a, b;
    exec::timer t;
    t.on_fire = &ignore;
    a.ex.arm(t, a.ex.now() + time::seconds(1));
    b.ex.arm(t, b.ex.now() + time::seconds(1)); // panics: armed already
    survived();
  }));
}

TEST_CASE("timer owner: the owner's own disarm passes the check") {
  // The control for the cases above: the same steps on one executor do not panic.
  env a;
  exec::timer first, later;
  first.on_fire = later.on_fire = &ignore;
  a.ex.arm(first, a.ex.now() + time::seconds(1));
  a.ex.arm(later, a.ex.now() + time::seconds(2));
  a.ex.disarm(later);
  a.ex.disarm(first);
  CHECK_EQ(a.ex.armed_timers(), 0u);
}
