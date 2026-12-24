// A valve that is turned open, one turn a second, and has five seconds for it.
#pragma once

#include <vtr/exec/executor.hpp>

// guide: valve
// True when the valve is open. Gives up when `stop` says so.
inline vtr::task<bool> open_valve(vtr::exec::executor& ex, int turns, vtr::io::cancel_token stop) {
  for (int turn = 0; turn < turns; ++turn)
    if (!co_await ex.sleep_for(vtr::time::seconds(1), stop)) // the wait was cut short
      co_return false;
  co_return true;
}

// The same, but for five seconds at most.
inline vtr::task<bool> open_in_time(vtr::exec::executor& ex, int turns,
                                    vtr::io::cancel_token stop = {}) {
  vtr::io::linked_cancel_source give_up(stop); // when `stop` does, or when time is up
  const vtr::exec::executor::deadline limit(ex, give_up.source(), ex.now() + vtr::time::seconds(5));
  co_return co_await open_valve(ex, turns, give_up.token());
}
// guide: end
