#include "kept_work.hpp"
#include "python.hpp"

#include <algorithm>
#include <utility>

namespace load {
namespace {

constexpr std::uint64_t lines_of_an_order = 3; // that this program asks for (shop.cpp)
constexpr std::uint64_t warm_sessions = 10'000;
constexpr std::uint32_t least_cache_seconds = 150; // contract.md, "Tokens"

std::int64_t more(std::uint64_t before, std::uint64_t after) noexcept {
  return static_cast<std::int64_t>(after) - static_cast<std::int64_t>(before);
}
std::string count_text(std::int64_t value) {
  return (value < 0 ? "-" : "") +
         with_commas(static_cast<std::uint64_t>(value < 0 ? -value : value));
}

// By how many rows the answers say that a table grew: at least by what was answered as done, and at
// most by all that was asked for, since what got lost may have been done.
struct growth {
  std::int64_t least = 0, most = 0;
  void add(int each, const call_tally& of) noexcept {
    const auto done = static_cast<std::int64_t>(of.right_in_all);
    const auto asked = static_cast<std::int64_t>(of.drawn);
    least += each * (each > 0 ? done : asked);
    most += each * (each > 0 ? asked : done);
  }
  // Nothing when `grew` is among them.
  [[nodiscard]] std::string wrong(std::int64_t grew, std::string_view what) const {
    if (grew >= least && grew <= most)
      return "";
    return "it has " + count_text(grew) + " " + std::string(what) +
           " more than before, and by the answers it has to have " +
           (grew < least ? "at least " + count_text(least) : "at most " + count_text(most));
  }
};

} // namespace

std::expected<shop_counts, std::string> count_shop() {
  script_answer said = ask_script(VTR_SUITE_DATABASE, {"--counts"});
  if (said.good)
    if (auto read = vtr::json::read<shop_counts>(said.text))
      return *std::move(read);
  constexpr std::string_view name = "database: ";
  if (said.text.starts_with(name))
    said.text.erase(0, name.size());
  return std::unexpected(said.text.empty() ? "the shop's database could not be asked"
                                           : std::move(said.text));
}

std::vector<std::string> not_kept(const scenario& of, const tally& run, const shop_counts& before,
                                  const shop_counts& after, std::size_t most_under_way) {
  growth orders, sessions;
  for (std::size_t i = 0; i < run.calls.size(); ++i) {
    const scenario::new_rows its = of.leaves(i);
    orders.add(its.orders, run.calls[i]);
    sessions.add(its.sessions, run.calls[i]);
  }
  // What was under way before the first count may have come behind it.
  const auto late = static_cast<std::int64_t>(most_under_way);
  orders.most += late;
  sessions.most += late;
  sessions.least -= late;
  const std::int64_t new_orders = more(before.orders, after.orders);
  std::vector<std::string> out = {
      orders.wrong(new_orders, "orders"),
      sessions.wrong(more(before.sessions, after.sessions), "sessions")};
  std::erase(out, "");
  if (more(before.lines, after.lines) != new_orders * std::int64_t{lines_of_an_order})
    out.push_back("its " + count_text(new_orders) + " new orders have " +
                  count_text(more(before.lines, after.lines)) + " lines, not 3 each");
  if (after.sold != after.taken)
    out.push_back("its new orders have " + count_text(after.sold) + " pieces, and " +
                  count_text(after.taken) + " were taken from the stock");
  return out;
}

std::string cache_text(const cache_use& all) {
  return "memcached did not have the session of " + with_commas(all.misses) + " requests, and " +
         with_commas(all.cold) + " carried one that it cannot have.";
}

std::string cache_doubt(std::span<const cache_use> runs, std::uint32_t seconds,
                        std::size_t most_under_way) {
  // Some were taken and never sent, and a few were still on their way at a count.
  const auto more_than = [&](std::uint64_t value) {
    return value + value / 50 + 2 * most_under_way;
  };
  // A warm session ends in the cache too, and comes again: once at least for each customer.
  const std::uint64_t renewed = warm_sessions * (1 + seconds / least_cache_seconds);
  for (const cache_use& each : runs) {
    if (more_than(each.misses) < each.cold)
      return "The server did not ask memcached for them, or they had been used before, so its work "
             "was easier than it is to be.";
    if (each.misses > more_than(each.cold) + renewed)
      return "The server does not keep sessions in memcached, or not for as long as it is to, or "
             "memcached is too small.";
  }
  return "";
}

} // namespace load
