#include "kept_work.hpp"
#include "course.hpp"
#include "python.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace load {
namespace {

constexpr std::uint64_t lines_of_an_order = 3; // that this program asks for (shop.cpp)
constexpr double warm_sessions = 10'000;
constexpr std::int64_t highest_customer = 10'000;
constexpr double least_cache_seconds = 150; // contract.md, "Tokens"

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
  void add(int each, std::uint64_t of_right, std::uint64_t of_drawn) noexcept {
    const auto done = static_cast<std::int64_t>(of_right);
    const auto asked = static_cast<std::int64_t>(of_drawn);
    least += each * (each > 0 ? done : asked);
    most += each * (each > 0 ? asked : done);
  }
  [[nodiscard]] bool has(std::int64_t grew) const noexcept { return grew >= least && grew <= most; }
  // Nothing when `grew` is among them.
  [[nodiscard]] std::string wrong(std::int64_t grew, std::string_view what) const {
    if (has(grew))
      return "";
    return "it has " + count_text(grew) + " " + std::string(what) +
           " more than before, and by the answers it has to have " +
           (grew < least ? "at least " + count_text(least) : "at most " + count_text(most));
  }
};

// The most sessions that a cache which keeps them can lack in a run, beside the new ones: each
// warm one that is asked for once for every time in which it can end there, and again when the next
// request for it comes before the first one has brought it. The square root is for the chance in
// how many different ones are drawn.
std::uint64_t renewed(const cache_use& run, std::uint32_t seconds) {
  const double times = 1 + std::floor(seconds / least_cache_seconds);
  const double drawn = static_cast<double>(run.warm) / times;
  const double different = -warm_sessions * std::expm1(drawn * std::log1p(-1 / warm_sessions));
  const double spread = std::sqrt(std::clamp(drawn - different, 0.0, warm_sessions - different));
  const double together = different * static_cast<double>(run.at_once) / warm_sessions;
  return static_cast<std::uint64_t>(std::ceil(times * (different + 5 * spread + together)));
}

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
                                  const shop_counts& after, std::uint64_t left_open) {
  growth orders, sessions, customers;
  for (std::size_t i = 0; i < run.calls.size(); ++i) {
    const call_tally& its = run.calls[i];
    const scenario::new_rows each = of.leaves(i);
    orders.add(each.orders, its.right_in_all, its.drawn);
    sessions.add(each.sessions, its.right_in_all, its.drawn);
    customers.add(each.orders, its.customers_right, its.customers_drawn);
  }
  const auto late = static_cast<std::int64_t>(left_open);
  orders.most += late;
  sessions.most += late;
  sessions.least -= late;
  customers.most += late * highest_customer;
  const std::int64_t new_orders = more(before.orders, after.orders);
  std::vector<std::string> out = {
      orders.wrong(new_orders, "orders"),
      sessions.wrong(more(before.sessions, after.sessions), "sessions")};
  std::erase(out, "");
  const std::string its = "its " + count_text(new_orders) + " new orders ";
  if (more(before.lines, after.lines) != new_orders * std::int64_t{lines_of_an_order})
    out.push_back(its + "have " + count_text(more(before.lines, after.lines)) +
                  " lines, not 3 each");
  if (after.sold - before.sold != after.taken - before.taken)
    out.push_back(its + "have " + count_text(after.sold - before.sold) + " pieces, and " +
                  count_text(after.taken - before.taken) + " were taken from the stock");
  if (after.bad_totals != before.bad_totals)
    out.push_back(count_text(more(before.bad_totals, after.bad_totals)) + " of " + its +
                  "have another total than their lines");
  if (after.bad_prices != before.bad_prices)
    out.push_back(count_text(more(before.bad_prices, after.bad_prices)) + " lines of " + its +
                  "have another price than the product");
  // With another number of orders their customers say nothing more.
  if (orders.has(new_orders) && !customers.has(more(before.customers, after.customers)))
    out.push_back(its + "are not those of the customers who sent them");
  return out;
}

cache_use use_of_cache(const scenario& of, const tally& run, const shop_counts& before,
                       const shop_counts& after, std::uint64_t left_open, std::uint64_t at_once) {
  cache_use out{.fresh = run.cold_sent,
                .stored = after.stored - before.stored,
                .asked = after.asked - before.asked,
                .fresh_right = run.cold_right,
                .left_open = left_open,
                .at_once = at_once};
  std::uint64_t drawn = 0;
  for (std::size_t i = 0; i < run.calls.size(); ++i) {
    if (of.has_session(i)) {
      out.session_right += run.calls[i].right_in_all;
      drawn += run.calls[i].drawn;
    }
    if (of.leaves(i).sessions > 0) {
      out.fresh += run.calls[i].drawn;
      out.fresh_right += run.calls[i].right_in_all;
    }
  }
  out.warm = drawn - std::min(drawn, run.cold_sent);
  return out;
}

std::string cache_text(std::span<const cache_use> runs) {
  std::uint64_t fresh = 0, stored = 0;
  for (const cache_use& each : runs) {
    fresh += each.fresh;
    stored += each.stored;
  }
  return "The server put " + with_commas(stored) + " sessions into memcached, and " +
         with_commas(fresh) + " were new to it.";
}

std::string growth_text(const shop_counts& before, const shop_counts& after) {
  const auto grew = [](std::uint64_t then, std::uint64_t now) {
    return size_text(static_cast<double>(now - std::min(then, now))); // a vacuum can shorten one
  };
  return "The shop's tables grew by " + grew(before.table_bytes, after.table_bytes) + ", to " +
         size_text(static_cast<double>(after.table_bytes)) + ", and PostgreSQL wrote " +
         grew(before.log_bytes, after.log_bytes) + " of its log.";
}

std::string cache_doubt(std::span<const cache_use> runs, std::uint32_t seconds) {
  for (const cache_use& each : runs) {
    // A question that got no answer in time may not have come to memcached, and the most that are
    // under way when it stands still are all.
    if (each.asked + each.at_once < each.session_right)
      return "It was asked for " + with_commas(each.asked) + " sessions, and " +
             with_commas(each.session_right) +
             " requests with one were answered: the server looks for them elsewhere, so its work "
             "was easier than it is to be.";
    if (each.stored < each.fresh_right)
      return "They had been used before, or the server does not keep each session there: its work "
             "was not what it is to be.";
    if (each.stored > each.fresh + each.left_open + renewed(each, seconds))
      return "The others were there and were gone again: the server does not keep them for as long "
             "as it is to, or memcached is too small.";
  }
  return "";
}

} // namespace load
