// What the person who runs the tool reads: a table of the runs, and under it what makes its
// numbers less than they seem.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "histogram.hpp"
#include "options.hpp"
#include "worker.hpp"

namespace load {

// "812,345".
[[nodiscard]] std::string with_commas(std::uint64_t value);
// A time with three digits that count, "7.42 ms"; "> 2.10 s" when the true one may be longer.
[[nodiscard]] std::string time_text(histogram::reading read);

// The run's line while others are still to come: "run 1 of 3: ...".
[[nodiscard]] std::string run_line(const options& what, std::size_t number, const tally& seen);

// The table of all runs, one tally for each. `threads` is what made the load, and
// `same_content` whether the answers' content was compared.
[[nodiscard]] std::string report(const options& what, std::size_t threads, bool same_content,
                                 std::span<const tally> runs);

} // namespace load
