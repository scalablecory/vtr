// Whether the shop's database has what a server answered that it did, and whether its cache was
// asked as a real one is. A server can give every right answer and keep nothing, and a session that
// was to be new to the cache can have been there: both are an easier work than the one that is
// measured.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>
#include <vtr/json/json.hpp>

#include "report.hpp"
#include "scenario.hpp"
#include "tally.hpp"

namespace load {

// What the databases hold at a moment: `database.py --counts`.
struct shop_counts {
  std::uint64_t orders = 0, lines = 0, sessions = 0;
  std::int64_t sold = 0, taken = 0; // pieces: in the lines of new orders, and gone from the stock
  std::uint64_t misses = 0;         // that memcached had since it began
  std::string cold_file;            // for cold_file
  static constexpr auto json = vtr::json::members();
};
// Of now. The error is a line for the person: no shop's database runs here.
// Throws: std::system_error when python3 cannot be started.
[[nodiscard]] std::expected<shop_counts, std::string> count_shop();

// What the database has and must not have after a run, or lacks, a line for each; none: all is as
// it was answered. `before` is of the moment before the run, and `most_under_way` is how many
// requests can have been under way then or at the end.
[[nodiscard]] std::vector<std::string> not_kept(const scenario& of, const tally& run,
                                                const shop_counts& before, const shop_counts& after,
                                                std::size_t most_under_way);

// "memcached did not have the session of 5,012 requests, and 5,003 carried one that it cannot
// have."
[[nodiscard]] std::string cache_text(const cache_use& all);
// What these runs, each of so many seconds from its connections to its end, show of a cache that is
// not used as a shop's is; empty: nothing.
[[nodiscard]] std::string cache_doubt(std::span<const cache_use> runs, std::uint32_t seconds,
                                      std::size_t most_under_way);

} // namespace load
