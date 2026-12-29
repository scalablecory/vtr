// Whether the shop's database has what a server answered that it did, and whether its cache was
// asked as a real one is. A server can give every right answer and keep nothing, and a session that
// was to be new to the cache can have been there: both are an easier work than the one that is
// measured. All counts are compared with those of before the run, so that one bad run is not the
// next one's fault.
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
  // Of the new orders: those whose total is not that of their lines, the lines whose price is not
  // the product's, and the numbers of their customers, added up.
  std::uint64_t bad_totals = 0, bad_prices = 0, customers = 0;
  std::uint64_t asked = 0, stored = 0; // memcached's look-ups and values, since it began
  std::string cold_file = {};          // for cold_file
  // The version of contract.md, what the data were made from, when this copy was started in UTC,
  // the size of its tables with their indexes, and how many of the orders are new.
  std::string contract = {}, data = {}, began = {};
  std::uint64_t bytes = 0, new_orders = 0;
  std::uint64_t log_bytes = 0;               // that PostgreSQL wrote since it began
  std::vector<std::uint16_t> ports = {};     // PostgreSQL's and memcached's
  std::string postgres = {}, memcached = {}; // their versions
  static constexpr auto json = vtr::json::members();
};
// Of now. The error is a line for the person: no shop's database runs here.
// Throws: std::system_error when python3 cannot be started.
[[nodiscard]] std::expected<shop_counts, std::string> count_shop();

// What the database has and must not have after a run, or lacks, a line for each; none: all is as
// it was answered. `before` is of the moment before the run, and `left_open` is how many requests
// of an earlier one the server may have done since then (tally::left_open).
[[nodiscard]] std::vector<std::string> not_kept(const scenario& of, const tally& run,
                                                const shop_counts& before, const shop_counts& after,
                                                std::uint64_t left_open);

// How a run used the cache, by the same counts, with at most `at_once` requests under way.
[[nodiscard]] cache_use use_of_cache(const scenario& of, const tally& run,
                                     const shop_counts& before, const shop_counts& after,
                                     std::uint64_t left_open, std::uint64_t at_once);
// "The server put 5,012 sessions into memcached, and 5,003 were new to it."
[[nodiscard]] std::string cache_text(std::span<const cache_use> runs);
// "The shop's tables grew by 12.0 MB, to 95.0 MB, and PostgreSQL wrote 45.1 MB of its log."
[[nodiscard]] std::string growth_text(const shop_counts& before, const shop_counts& after);
// What these runs, each of so many seconds from its connections to its end, show of a cache that is
// not used as a shop's is; empty: nothing.
[[nodiscard]] std::string cache_doubt(std::span<const cache_use> runs, std::uint32_t seconds);

} // namespace load
