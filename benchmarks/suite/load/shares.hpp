// The load at the rates at which the server uses the shares of its processors that --server-cpu
// names: looks for each rate, with more connections when the server only waits, and measures there.
#pragma once

#include "options.hpp"
#include "run_watch.hpp"

namespace load {

// The load at each share that was asked for. The program's exit status. Throws: as measure_runs().
[[nodiscard]] int measure_shares(const options& what, const bench& on);

} // namespace load
