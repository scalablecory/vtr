// The wait that opens its line (decision 0237), over a gate that records: when it opens, and
// that the waiter is in place by then.
#include <vtr/coro/task.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

#include <vector>

using namespace vtr;

namespace {
struct recording_gate {
  static inline std::vector<unsigned> opened;
  // Set: a device that interrupts the moment its line opens, and a poll at once.
  static inline exec::interrupt_sink* raise_in = nullptr;
  static void open(unsigned line) noexcept {
    opened.push_back(line);
    if (raise_in != nullptr) {
      raise_in->raise(line);
      raise_in->poll();
    }
  }
};
using gated_source = exec::basic_interrupt_source<recording_gate>;
using lines = std::vector<unsigned>;

struct env {
  sim::world world{1};
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  gated_source irq{ex};
  int woken = 0, canceled = 0;
  env() {
    recording_gate::opened.clear();
    recording_gate::raise_in = nullptr;
  }
  void interrupt(unsigned line) {
    irq.raise(line);
    irq.poll();
  }
  void run_tasks() { ex.run_ready(16); }
};

task<void> wait_for(env& e, unsigned line, int times, io::cancel_token stop = {}) {
  for (int i = 0; i < times; ++i) {
    const auto raised = co_await e.irq.wait(line, stop);
    ++(raised ? e.woken : e.canceled);
  }
}
task<void> pause_between_waits(env& e) {
  (void)co_await e.irq.wait(1);
  co_await e.ex.sleep_for(time::milliseconds(20));
  (void)co_await e.irq.wait(1);
}
} // namespace

static_assert(sizeof(exec::interrupt_source) ==
              sizeof(exec::basic_interrupt_source<exec::no_gate>));

TEST_CASE("interrupt gate: each wait that sleeps opens its own line once") {
  env e;
  auto first = wait_for(e, 3, 3);
  auto second = wait_for(e, 7, 1);
  first.handle().resume();
  CHECK(recording_gate::opened == lines({3}));
  second.handle().resume();
  CHECK(recording_gate::opened == lines({3, 7}));
  e.interrupt(3);
  CHECK(recording_gate::opened == lines({3, 7})); // its task has not run: nothing is served
  e.run_tasks();
  CHECK_EQ(e.woken, 1);
  CHECK(recording_gate::opened == lines({3, 7, 3}));
  e.irq.raise(3);
  e.interrupt(7);
  e.run_tasks();
  CHECK_EQ(e.woken, 3);
  CHECK(recording_gate::opened == lines({3, 7, 3, 3}));
}

TEST_CASE("interrupt gate: a line opens once its waiter is in place") {
  env e;
  recording_gate::raise_in = &e.irq;
  auto t = wait_for(e, 5, 1);
  t.handle().resume();
  e.run_tasks();
  CHECK_EQ(e.woken, 1);
}

TEST_CASE("interrupt gate: a wait that does not sleep leaves its line shut") {
  env e;
  e.interrupt(2); // latched: a wait reports it, and it is not served yet
  auto latched = wait_for(e, 2, 1);
  latched.handle().resume();
  CHECK_EQ(e.woken, 1);
  CHECK(recording_gate::opened.empty());

  io::cancel_source stop;
  stop.request_cancel();
  auto stopped = wait_for(e, 2, 1, stop.token());
  stopped.handle().resume();
  CHECK_EQ(e.canceled, 1);
  CHECK(recording_gate::opened.empty());
}

TEST_CASE("interrupt gate: a line raised and not yet polled is opened, and wakes once") {
  env e;
  e.irq.raise(4);
  auto t = wait_for(e, 4, 2);
  t.handle().resume();
  CHECK(recording_gate::opened == lines({4}));
  e.interrupt(4); // the interrupt more, from a device that still holds the line
  e.run_tasks();
  CHECK_EQ(e.woken, 1);
  CHECK(!e.irq.poll());
}

TEST_CASE("interrupt gate: a driver that sleeps before it waits keeps its line shut") {
  env e;
  auto t = pause_between_waits(e);
  t.handle().resume();
  e.interrupt(1);
  e.run_tasks();
  CHECK(recording_gate::opened == lines({1}));
  e.world.wait(e.ex.next_timer());
  e.ex.fire_timers();
  e.run_tasks();
  CHECK(recording_gate::opened == lines({1, 1}));
}
