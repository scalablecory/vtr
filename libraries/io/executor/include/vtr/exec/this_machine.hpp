// The computer that a program runs on, for Linux and Windows (launch.hpp):
//
//   task<int> fly(exec::executor& ex);
//   int main() { return exec::run(fly); }
//
// It sleeps until the next timer and has no other events. A program with sockets gives its
// ring or port instead, `exec::run(ring, serve)`, whose deadlines are on the same clock
// (vtr/time/system_clock.hpp). An image has neither: it names its board's machine, and
// does not link this one.
#pragma once

#include <vtr/core/panic.hpp>
#include <vtr/exec/launch.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/time/system_clock.hpp>
#include <vtr/time/time.hpp>

namespace vtr::exec {

// The system's clock, and a sleep in place of events. It has no state.
struct this_machine : time::system_clock {
  bool poll() noexcept { return false; }
  // Sleeps until then. With no deadline it panics: every task waits for what cannot come.
  void wait(time::instant deadline) noexcept {
    if (deadline == time::instant::max()) [[unlikely]]
      vtr::panic("exec::run: every task waits for something that cannot come");
    sleep_until(deadline);
  }
};

// Throws: what launch and its task throw (launch.hpp).
template <class Launch>
  requires detail::launches<Launch, this_machine>
auto run(Launch&& launch) {
  this_machine machine;
  return detail::run_program(machine, machine, launch);
}
// On a machine with no clock of its own, as a ring and a port are.
template <io::blocking_event_source Machine, class Launch>
  requires(!time::clock<Machine> && detail::launches<Launch, Machine>)
auto run(Machine& machine, Launch&& launch) {
  time::system_clock clock;
  return detail::run_program(machine, clock, launch);
}

} // namespace vtr::exec
