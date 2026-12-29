#include "report.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string_view>
#include <vector>

namespace load {
namespace {

// Over this share of its time the tool may be what limits the requests.
constexpr double busy_share = 0.7;
// Under this share of its processors a server is not full.
constexpr double full_share = 0.85;
// How far the share of the runs may be from the one that the rate was found for.
constexpr double share_moved = 0.05;

std::string percent(double share) {
  std::array<char, 32> text;
  std::snprintf(text.data(), text.size(), "%.1f %%", share * 100);
  return text.data();
}

std::string padded(std::string text, std::size_t width) {
  return text.size() < width ? std::string(width - text.size(), ' ') + text : text;
}

std::uint64_t a_second(const options& what, std::uint64_t in_time) {
  return (in_time + what.seconds / 2) / what.seconds;
}

double mean(double a, double b) { return a / 2 + b / 2; }
std::uint64_t mean(std::uint64_t a, std::uint64_t b) { return (a + b) / 2; }
histogram::reading mean(const histogram::reading& a, const histogram::reading& b) {
  return {vtr::time::nanoseconds((a.time.ns + b.time.ns) / 2), a.at_least || b.at_least};
}

struct row {
  std::string_view name;
  std::vector<std::string> cells; // median, lowest, highest; or the one run's
};

// The median, lowest and highest of the runs' values, by `less`.
template <class Value, class Less>
std::vector<Value> of_runs(std::vector<Value> values, Less less) {
  std::sort(values.begin(), values.end(), less);
  if (values.size() == 1)
    return values;
  return {mean(values[(values.size() - 1) / 2], values[values.size() / 2]), values.front(),
          values.back()};
}

row times(std::string_view name, std::span<const tally> runs, auto read) {
  std::vector<histogram::reading> values;
  for (const tally& each : runs)
    values.push_back(read(each));
  row out{name, {}};
  for (const auto& value :
       of_runs(std::move(values), [](const auto& a, const auto& b) { return a.time < b.time; }))
    out.cells.push_back(time_text(value));
  return out;
}

std::string share(std::uint64_t part, std::uint64_t whole) {
  const double percent = 100.0 * static_cast<double>(part) / static_cast<double>(whole);
  std::array<char, 32> text;
  if (percent < 0.01)
    return "under 0.01 %";
  std::snprintf(text.data(), text.size(), percent < 1 ? "%.2f %%" : "%.1f %%", percent);
  return text.data();
}

// What went wrong, a line for each kind.
void add_failures(std::string& out, const tally& all) {
  const auto line = [&](std::uint64_t count, std::string_view what) {
    if (count != 0)
      out += with_commas(count) + (count == 1 ? " request (" : " requests (") +
             share(count, all.asked) + ") " + std::string(what) + "\n";
  };
  line(all.wrong_status, "got another status than the first answer had, as " +
                             std::to_string(all.other_status) + ", and do not count as done.");
  if (all.wrong_status != 0 && all.other_status == 503)
    out += "503 is a server's word for too much: it may take fewer --connections.\n";
  line(all.wrong_content,
       "got a content of another length than the first answer had, and do not count as done.");
  line(all.changed, "got another content than the first answer had, and do not count as done.");
  line(all.lost, "got lost with their connection, and do not count as done.");
  line(all.dropped, "were dropped: the server ended the connection without a word and without an "
                    "answer. They were sent again, and the time of both tries is in the times "
                    "above.");
  line(all.sent_again, "were sent again, as the server had said that it ends the connection, or "
                       "ended one that was idle for long. That is ordinary.");
  line(all.unanswered, "had no answer 2 seconds after the end. The wait so far is in the times "
                       "above.");
  if (all.failed_connects != 0)
    out += with_commas(all.failed_connects) + " times the server did not take a connection.\n";
}

} // namespace

std::string with_commas(std::uint64_t value) {
  std::string out = std::to_string(value);
  for (std::size_t at = out.size(); at > 3;) {
    at -= 3;
    out.insert(at, ",");
  }
  return out;
}

std::string time_text(histogram::reading read) {
  struct unit {
    double ns;
    const char* name;
  };
  constexpr std::array<unit, 3> units = {{{1e3, "us"}, {1e6, "ms"}, {1e9, "s"}}};
  const auto ns = static_cast<double>(read.time.ns);
  // 999.5 us is written as 1.00 ms.
  std::size_t which = 0;
  while (which + 1 < units.size() && ns >= units[which + 1].ns * 0.9995)
    ++which;
  const double value = ns / units[which].ns;
  const int digits = value < 9.995 ? 2 : value < 99.95 ? 1 : 0;
  std::array<char, 48> text;
  std::snprintf(text.data(), text.size(), "%s%.*f %s", read.at_least ? "> " : "", digits, value,
                units[which].name);
  return text.data();
}

std::string run_line(const options& what, std::size_t number, const tally& seen) {
  return "run " + std::to_string(number) + " of " + std::to_string(what.runs) + ": " +
         with_commas(a_second(what, seen.done_in_time)) + " requests a second, P50 " +
         time_text(seen.latency.within(500)) + ", P99 " + time_text(seen.latency.within(990)) +
         (seen.went_wrong() != 0 ? "; " + with_commas(seen.went_wrong()) + " went wrong" : "") +
         "\n";
}

double median(std::vector<double> values) { return of_runs(std::move(values), std::less<>())[0]; }

std::string in_line_text(double part) {
  return "Its threads stood in line for a processor for " + percent(part) +
         " of the time that they wanted one";
}

bool held(const tally& all) noexcept {
  // Both edges have requests under way, and those of a random schedule vary by the root of their
  // number: a slow server that keeps up has now more and now fewer.
  const auto due = static_cast<double>(all.due_in_time);
  const auto ended = static_cast<double>(all.ended_in_time);
  const double at_the_edges = std::max(0.0, 2 * static_cast<double>(all.asked) - due - ended);
  return due - ended <= 0.02 * due + 5 + 3 * std::sqrt(at_the_edges);
}

std::string report(const options& what, std::size_t threads, bool same_content,
                   std::span<const tally> runs, const server_use& server) {
  tally all;
  for (const tally& each : runs)
    all.add(each);

  std::string out = "\nhttp://" + what.to.authority + what.to.path + "\nHTTP/1.1, " +
                    with_commas(what.connections) +
                    (what.connections == 1 ? " connection, " : " connections, ") +
                    with_commas(what.at_once) + " at once on each, ";
  out += what.rate > 0 ? with_commas(static_cast<std::uint64_t>(what.rate)) + " requests a second"
                       : std::string("as many requests as are answered");
  if (!what.server_cpu.empty())
    out += " for " + std::to_string(what.server_cpu.front()) + " % of the server's processors";
  out += "\n" + std::to_string(what.runs) + (what.runs == 1 ? " run of " : " runs of ") +
         std::to_string(what.seconds) + " s after " + std::to_string(what.warm_up) +
         " s of warm-up, " + std::to_string(threads) +
         (threads == 1 ? " thread makes" : " threads make") + " the load\n\n";
  if (all.right == 0) {
    out += "No right answer came.\n";
    add_failures(out, all);
    return out;
  }

  std::vector<row> rows;
  const auto rates = [&](std::string_view name, std::uint64_t tally::*in_time) {
    std::vector<std::uint64_t> values;
    for (const tally& each : runs)
      values.push_back(a_second(what, each.*in_time));
    row out_row{name, {}};
    for (const std::uint64_t value : of_runs(std::move(values), std::less<>()))
      out_row.cells.push_back(with_commas(value));
    rows.push_back(std::move(out_row));
  };
  if (what.rate > 0) // drawn at random, so a short run has some more or fewer than the rate
    rates("due a second", &tally::due_in_time);
  rates("requests a second", &tally::done_in_time);
  double share = 0; // the median, when it is known
  if (!server.shares.empty()) {
    row used{"server's CPU", {}};
    const std::vector<double> values = of_runs(server.shares, std::less<>());
    for (const double value : values)
      used.cells.push_back(percent(value));
    share = values.front();
    rows.push_back(std::move(used));
  }
  rows.push_back(times("latency P50", runs, [](const tally& t) { return t.latency.within(500); }));
  rows.push_back(times("latency P90", runs, [](const tally& t) { return t.latency.within(900); }));
  rows.push_back(times("latency P99", runs, [](const tally& t) { return t.latency.within(990); }));
  rows.push_back(times("latency maximum", runs, [](const tally& t) { return t.latency.most(); }));
  constexpr std::size_t name_width = 18;
  constexpr std::size_t cell_width = 13;
  if (runs.size() > 1)
    out += std::string(name_width, ' ') + padded("median", cell_width) +
           padded("lowest", cell_width) + padded("highest", cell_width) + "\n";
  for (const row& each : rows) {
    out += std::string(each.name) + std::string(name_width - each.name.size(), ' ');
    for (const std::string& cell : each.cells)
      out += padded(cell, cell_width);
    out += "\n";
  }
  out += "\n";

  add_failures(out, all);
  if (what.rate > 0) {
    const std::uint64_t all_seconds = std::uint64_t{what.seconds} * runs.size();
    if (!held(all))
      out += "The rate was not held: " + with_commas(all.due_in_time / all_seconds) +
             " requests were due a second, and " + with_commas(all.ended_in_time / all_seconds) +
             " ended, so the times grow with the length of the run.\n";
    out += "A time counts from the moment that a request was due. Of it the tool itself took at "
           "least P50 " +
           time_text(all.lateness.within(500)) + ", P99 " + time_text(all.lateness.within(990)) +
           ".\n";
    if (all.lateness.within(500).time * 10 > all.latency.within(500).time ||
        all.lateness.within(990).time * 10 > all.latency.within(990).time)
      out += "That is over a tenth: these times are the tool's as much as the server's.\n";
  } else if (!server.shares.empty() && share < full_share) {
    out += "The server's processors were not full: it waited for something else, as a disk or a "
           "database, or for more --connections.\n";
  } else {
    out += "The server had all that it could do, so these are the times of a full server. --rate "
           "or --server-cpu shows those at a set load.\n";
  }
  if (!server.shares.empty())
    out += "The server's CPU is what " + server.name + " computed, of the time of " +
           (server.processors == 1 ? "1 processor"
                                   : std::to_string(server.processors) + " processors") +
           ": it has no more threads, or may use no more.\n";
  if (server.in_line > much_in_line)
    out += in_line_text(server.in_line) + ", so the times are longer than its own.\n";
  if (!what.server_cpu.empty() && std::abs(share - what.server_cpu.front() / 100.0) > share_moved)
    out += "That is not the share that the rate was found for: the server's work for a request "
           "has changed since, or varies.\n";
  const auto computed = static_cast<double>(all.used.computed.ns);
  const auto waited = static_cast<double>(all.used.in_line.ns);
  if (waited > much_in_line * (waited + computed))
    out += "The tool's threads stood in line for a processor for " +
           percent(waited / (waited + computed)) +
           " of the time that they wanted one, and that is in the times above: stop other "
           "programs, or give the tool processors of its own with taskset.\n";
  const double busy = computed /
                      (1e9 * what.seconds * static_cast<double>(threads * runs.size()));
  if (busy > busy_share) {
    std::array<char, 128> text;
    std::snprintf(text.data(), text.size(),
                  "The tool's threads were busy for %.0f %% of the time: the server may be able to "
                  "do more.\n",
                  busy * 100);
    out += text.data();
  }
  if (!same_content)
    out += "The first two answers differed, so only the status of the others was checked.\n";
  if (all.page_changes)
    out += "The page changes: most answers had the status and the length of the first one, and "
           "other bytes. So only status and length were checked.\n";
  return out;
}

std::string summary(const options& what, std::span<const share_result> all) {
  constexpr std::size_t width = 13;
  std::string out = "\nserver's CPU    requests a second" + padded("P50", width) +
                    padded("P90", width) + padded("P99", width) + "\n";
  for (const share_result& each : all) {
    std::vector<std::uint64_t> rates;
    for (const tally& run : each.runs)
      rates.push_back(a_second(what, run.done_in_time));
    out += padded(percent(each.share), 12) +
           padded(with_commas(of_runs(std::move(rates), std::less<>()).front()), 21);
    for (const std::uint32_t place : {500U, 900U, 990U})
      out +=
          padded(times("", each.runs, [place](const tally& t) { return t.latency.within(place); })
                     .cells.front(),
                 width);
    out += "\n";
  }
  return out;
}

} // namespace load
