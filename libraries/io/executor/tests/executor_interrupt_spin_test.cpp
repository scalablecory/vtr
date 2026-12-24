// A driver that waits without serving its device (decision 0237). Built with
// VTR_DEBUG_CHECKS (CMakeLists.txt), the setting under which a source with a gate counts it:
// a binary of its own, so that no program has the source in two layouts.
#ifndef VTR_DEBUG_CHECKS
#error "executor_interrupt_spin_test is built with VTR_DEBUG_CHECKS"
#endif

#include <vtr/coro/task.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
// A device that holds its line for ever: opening the line raises it.
struct held_gate {
  static inline exec::interrupt_sink* sink = nullptr;
  static void open(unsigned line) noexcept { sink->raise(line); }
};
using held_source = exec::basic_interrupt_source<held_gate>;
constexpr std::uint32_t limit = held_source::max_raised_in_a_row, never = ~std::uint32_t{0};

template <class Source>
task<void> never_serves(Source& irq) {
  for (;;)
    (void)co_await irq.wait(12);
}

// `waits` waits on line 12, each woken by a poll. Every `quiet_every`th time, a poll before
// it finds only another line raised.
template <class Source>
bool spin(std::uint32_t waits, std::uint32_t quiet_every = never) {
  sim::world world{1};
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  Source irq(ex);
  held_gate::sink = &irq;
  auto t = never_serves(irq);
  t.handle().resume();
  for (std::uint32_t i = 1; i < waits; ++i) {
    if (i % quiet_every == 0) {
      irq.pending_word().store(exec::interrupt_word{1} << 9);
      irq.poll();
    }
    irq.raise(12); // still held; a source without a gate is raised here alone
    irq.poll();
    ex.run_ready(4);
  }
  return true;
}
} // namespace

TEST_CASE("interrupt spin: a line raised at every poll panics, and is named") {
  CHECK(testing::holds_in_child([] { return spin<held_source>(limit); }));
  const auto [panicked, message] = testing::panics_with([] {
    spin<held_source>(limit + 1);
    testing::exit_child(0);
  });
  CHECK(panicked);
  CHECK(message.find("interrupt line 12") != std::string::npos);
}

TEST_CASE("interrupt spin: a poll that finds the line quiet starts the count again") {
  CHECK(testing::holds_in_child([] { return spin<held_source>(3 * limit, limit / 2); }));
}

TEST_CASE("interrupt spin: a source without a gate counts nothing") {
  CHECK(testing::holds_in_child([] { return spin<exec::interrupt_source>(2 * limit); }));
}
