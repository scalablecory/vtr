// exec::on_line (decision 0246): a device that holds its line until it is served, under exec::run
// with a source that sleeps, on a simulated machine whose handler shuts the line.
#include <cstdint>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
constexpr unsigned line = 5;

// The machine: one line, which its handler shuts, and the device that holds it.
struct machine {
  static inline exec::interrupt_sink* sink = nullptr;
  static inline bool shut = true;  // as it is before a program opens it
  static inline bool held = false; // by the device
  static inline unsigned interrupts = 0, openings = 0;

  static void reset() {
    sink = nullptr;
    shut = true;
    held = false;
    interrupts = openings = 0;
  }
  // The interrupt, if the line is held and open.
  static void look() noexcept {
    if (!held || shut || sink == nullptr)
      return;
    shut = true;
    ++interrupts;
    sink->raise(line);
  }
};
struct line_gate {
  static void open(unsigned which) noexcept {
    if (which != line)
      return;
    ++machine::openings;
    machine::shut = false;
    machine::look();
  }
};

// Does a piece of work for each event, `at_once` in one poll, and lets go of the line when none is
// left.
struct device {
  exec::executor* ex = nullptr;
  unsigned waiting = 0, done = 0, polls = 0, at_once = 1;
  time::instant deadline = time::instant::max();

  void event() {
    ++waiting;
    machine::held = true;
    machine::look();
  }
  bool poll() noexcept {
    ++polls;
    if (waiting == 0)
      return false;
    const unsigned now = waiting < at_once ? waiting : at_once;
    waiting -= now;
    done += now;
    machine::held = waiting != 0;
    return true;
  }
  [[nodiscard]] time::instant next_deadline() const noexcept { return deadline; }
};
// One that does not say when it wants to be polled.
struct plain_device {
  bool poll() noexcept { return false; }
};
// One that holds its line until it is told that the interrupt was taken.
struct latched_device {
  unsigned causes = 0, acknowledged = 0, polls = 0;
  bool polled_first = false;

  std::uint32_t acknowledge() noexcept {
    ++acknowledged;
    machine::held = false;
    return std::exchange(causes, 0u);
  }
  bool poll() noexcept {
    ++polls;
    polled_first = polled_first || causes != 0;
    return false;
  }
};
// Its acknowledge() is for something else: it says nothing.
struct other_device {
  unsigned acknowledged = 0;
  void acknowledge() noexcept { ++acknowledged; }
  bool poll() noexcept { return false; }
};

// The world, but asleep it sees no event of the device: only an interrupt wakes the program.
struct sleeper {
  sim::world* world;
  exec::interrupt_sink* sink;
  bool poll() noexcept { return world->poll(); }
  void wait(time::instant deadline) noexcept {
    while (!sink->pending() && world->now() < deadline && world->pending_events() != 0)
      world->wait(deadline < world->next_event() ? deadline : world->next_event());
    if (!sink->pending() && world->pending_events() == 0 && deadline != time::instant::max())
      world->wait(deadline);
  }
};

struct env {
  sim::world world{1};
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  exec::basic_interrupt_source<line_gate> irq{ex};
  device dev{};
  env() {
    machine::reset();
    machine::sink = &irq;
  }
  sleeper idle{&world, &irq};
};

task<void> until(env& e, unsigned done, time::instant limit) {
  while (e.dev.done < done && e.ex.now() < limit)
    (void)co_await e.ex.sleep_for(time::seconds(1));
}
} // namespace

static_assert(io::event_source<exec::on_line<line_gate, device>>);
static_assert(exec::tells_deadline<exec::on_line<line_gate, device>>);

TEST_CASE("on_line: it opens the line at first, and again each time the device was served") {
  env e;
  exec::on_line held(e.irq, line, e.dev);
  CHECK_EQ(machine::openings, 1u);
  for (int i = 1; i <= 5; ++i)
    e.world.after(time::milliseconds(100 * i), [&] { e.dev.event(); });
  exec::run(e.ex, until(e, 5, time::instant{} + time::seconds(3)), e.idle, e.irq, held);
  CHECK_EQ(e.dev.done, 5u);
  CHECK_EQ(machine::interrupts, 5u);
  CHECK_EQ(machine::openings, 6u);
  CHECK(e.world.now() <= time::instant{} + time::seconds(1)); // each was served as it came
}

TEST_CASE("on_line: a device with work left when the line opens interrupts again") {
  env e;
  exec::on_line held(e.irq, line, e.dev);
  e.world.after(time::milliseconds(1), [&] { // the interrupt of the first finds all three
    e.dev.event();
    e.dev.event();
    e.dev.event();
  });
  exec::run(e.ex, until(e, 3, time::instant{} + time::seconds(3)), e.idle, e.irq, held);
  CHECK_EQ(e.dev.done, 3u);
  CHECK(machine::interrupts >= 2u);
  CHECK(!machine::shut);
  CHECK(!machine::held);
}

TEST_CASE("on_line: the line is opened after the poll, not before it") {
  env e;
  exec::on_line held(e.irq, line, e.dev);
  e.dev.event();
  e.irq.poll();
  CHECK_EQ(machine::interrupts, 1u);
  CHECK(held.poll());
  CHECK_EQ(e.dev.done, 1u);
  CHECK_EQ(machine::interrupts, 1u); // opened before the poll, the device would hold it still
  CHECK(!machine::shut);
}

TEST_CASE("on_line: without an interrupt the device is polled and the line left alone") {
  env e;
  exec::on_line held(e.irq, line, e.dev);
  machine::shut = true;
  CHECK(!held.poll());
  CHECK_EQ(e.dev.polls, 1u);
  CHECK_EQ(machine::openings, 1u);
  CHECK(machine::shut);
}

TEST_CASE("on_line: a device that holds the line until it is told is told once per interrupt") {
  env e;
  latched_device latched;
  exec::on_line held(e.irq, line, latched);
  CHECK(!held.poll()); // no interrupt: it is polled, and not told
  CHECK_EQ(latched.acknowledged, 0u);
  latched.causes = 2;
  machine::held = true;
  machine::look();
  e.irq.poll();
  CHECK(held.poll());
  CHECK_EQ(latched.acknowledged, 1u);
  CHECK(!latched.polled_first);
  CHECK_EQ(machine::interrupts, 1u); // the line was opened, and nobody held it
  CHECK(!machine::shut);
  CHECK_EQ(latched.polls, 2u);

  other_device other;
  exec::on_line same(e.irq, line, other);
  machine::held = true;
  machine::look();
  machine::held = false;
  e.irq.poll();
  CHECK(same.poll());
  CHECK_EQ(other.acknowledged, 0u);
}

TEST_CASE("on_line: it says when its device wants to be polled, if the device does") {
  env e;
  exec::on_line held(e.irq, line, e.dev);
  CHECK(held.next_deadline() == time::instant::max());
  e.dev.deadline = time::instant{} + time::seconds(7);
  CHECK(held.next_deadline() == time::instant{} + time::seconds(7));
  CHECK(!exec::tells_deadline<exec::on_line<line_gate, plain_device>>);
}
