// A valve that is turned open, one turn a second, and has five seconds for it.
#pragma once

#include <vtr/exec/executor.hpp>
#include <vtr/io/within.hpp>

// guide: valve
// True when the valve is open, false when `stop` came first.
inline vtr::task<bool> open_valve(vtr::exec::executor& ex, int turns, vtr::io::cancel_token stop) {
  for (int turn = 0; turn < turns; ++turn)
    if (!co_await ex.sleep_for(vtr::time::seconds(1), stop)) // the wait was cut short
      co_return false;
  co_return true;
}

// The same, but for five seconds at most.
inline vtr::task<bool> open_in_time(vtr::exec::executor& ex, int turns,
                                    vtr::io::cancel_token stop = {}) {
  co_return co_await vtr::io::within(ex, vtr::time::seconds(5), stop, [&](auto stop_or_late) {
    return open_valve(ex, turns, stop_or_late);
  });
}
// guide: end
