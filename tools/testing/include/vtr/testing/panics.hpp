// Whether a call panics, for hosted tests of a contract violation (`VTR_ASSERT`, a
// precondition): the call runs in a child process with core dumps off (writing one takes
// about a second), and a panic is the child ending in abort(). Hosted only; a freestanding
// image tests its panics by the QEMU run's exit status.
//
// Where the system has fork (src/child_posix.cpp), the child is a copy of the test at the
// call. Windows has none, so there (src/child_windows.cpp) the child is the same program
// started again: it runs the same test case from its start, answers each earlier child
// call with what the parent saw, and makes this one. So a test case that uses these does
// the same steps each time it runs, up to its last child call: no real clock, port or
// unseeded random number decides whether or in what order it makes them. When the second
// run makes another call where this one belongs, makes none, or panics or crashes on the
// way there, the whole test program ends at once with a message and fails; so it does there
// when a child makes a child call of its own. Two calls of one lambda, in a loop say,
// cannot be told apart by that check. An earlier call is answered without its text, so
// in a run of sim::search, which a failed check ends, no check reads one. There is room for
// some 1,500 calls in a test case, and one more ends the program there.
#pragma once

#include <string>
#include <utility>
#include <vtr/testing/testing.hpp>

namespace vtr::testing {

// How a child process ended.
struct child_end {
  // By exit (with `code`), in abort(), or by a crash.
  enum class kind : unsigned char { exited, aborted, crashed };
  kind how = kind::crashed;
  int code = 0;
  std::string text; // what it wrote to stderr, when that was asked for
};

// Runs `call(context)` in a child process, which exits 0 when the call returns, and waits
// for its end. With `capture`, the child's stderr is returned instead of shown.
child_end run_in_child(void (*call)(void* context), void* context, bool capture = false);

// In a child: ends it, as a crash, if it still runs after `seconds`, 1 or more.
void limit_child(unsigned seconds) noexcept;

namespace panics_detail {
template <class F>
child_end in_child(F& call, bool capture) {
  return run_in_child([](void* context) { (*static_cast<F*>(context))(); }, &call, capture);
}
} // namespace panics_detail

// True when `call()` aborts. `call` runs in the child only; a child that returns from it
// exits 0, so a call that does not panic reads false.
template <class F>
bool panics(F call) {
  return panics_detail::in_child(call, false).how == child_end::kind::aborted;
}

// The same, and what the child wrote to stderr: the panic's message.
template <class F>
std::pair<bool, std::string> panics_with(F call) {
  child_end end = panics_detail::in_child(call, true);
  return {end.how == child_end::kind::aborted, std::move(end.text)};
}

// True when `call()` aborts and the child wrote `text`, a part of the panic's message.
template <class F>
bool panics_saying(const char* text, F call) {
  const auto [aborted, said] = panics_with(call);
  return aborted && said.find(text) != std::string::npos;
}

// True when `call()` returns true in a child process: for a repro that may crash its binary
// (a use-after-free), so the binary's other cases still run. A crash, a panic or a false
// reads false; the child's own CHECKs are not counted, so `call` returns what it saw. With
// `limit_seconds`, a call that takes longer reads false too: for one that may spin.
template <class F>
bool holds_in_child(F call, unsigned limit_seconds = 0) {
  auto exits = [&call, limit_seconds] {
    if (limit_seconds != 0)
      limit_child(limit_seconds);
    exit_child(call() ? 0 : 1);
  };
  const child_end end = panics_detail::in_child(exits, false);
  return end.how == child_end::kind::exited && end.code == 0;
}

} // namespace vtr::testing
