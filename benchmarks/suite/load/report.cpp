#include "report.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <string_view>
#include <vector>

namespace load {
namespace {

// Over this share of its time the tool may be what limits the requests.
constexpr double busy_share = 0.7;
// A rate counts as held when so much of what was asked was done in time.
constexpr double held_share = 0.98;

std::string padded(std::string text, std::size_t width) {
  return text.size() < width ? std::string(width - text.size(), ' ') + text : text;
}

std::uint64_t a_second(const options& what, const tally& seen) {
  return (seen.done_in_time + what.seconds / 2) / what.seconds;
}

struct row {
  std::string_view name;
  std::vector<std::string> cells; // median, lowest, highest; or the one run's
};

// The middle, lowest and highest of the runs' values, by `less`.
template <class Value, class Less>
std::vector<Value> of_runs(std::vector<Value> values, Less less) {
  std::sort(values.begin(), values.end(), less);
  if (values.size() == 1)
    return values;
  return {values[(values.size() - 1) / 2], values.front(), values.back()};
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
      out += with_commas(count) + " requests (" + share(count, all.asked) + ") " +
             std::string(what) + "\n";
  };
  line(all.wrong_status, "were answered with another status than the first answer had, as " +
                             std::to_string(all.other_status) + ". They do not count as done.");
  if (all.wrong_status != 0 && all.other_status == 503)
    out += "503 is a server's word for too much: it may take fewer --connections.\n";
  line(all.wrong_content, "were answered with another content than the first answer had. They do "
                          "not count as done.");
  line(all.lost, "were lost with their connection. They do not count as done.");
  line(all.unanswered, "had no answer 2 seconds after the end. Their waits so far are in the "
                       "times above.");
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
         with_commas(a_second(what, seen)) + " requests a second, P50 " +
         time_text(seen.latency.within(500)) + ", P99 " + time_text(seen.latency.within(990)) +
         "\n";
}

std::string report(const options& what, std::size_t threads, bool same_content,
                   std::span<const tally> runs) {
  tally all;
  for (const tally& each : runs)
    all.add(each);

  std::string out = "\nhttp://" + what.to.authority + what.to.path + "\nHTTP/1.1, " +
                    with_commas(what.connections) + " connections, " + with_commas(what.at_once) +
                    " at once on each, ";
  out += what.rate > 0 ? with_commas(static_cast<std::uint64_t>(what.rate)) + " requests a second"
                       : std::string("as many requests as are answered");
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
  {
    std::vector<std::uint64_t> values;
    for (const tally& each : runs)
      values.push_back(a_second(what, each));
    row first{"requests a second", {}};
    for (const std::uint64_t value : of_runs(std::move(values), std::less<>()))
      first.cells.push_back(with_commas(value));
    rows.push_back(std::move(first));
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
    // A few are always under way at the end, which is much of a small number.
    const double held = held_share * static_cast<double>(all.asked) - 5;
    if (static_cast<double>(all.done_in_time) < held) {
      out += "The rate was not held: the server did " +
             with_commas(all.done_in_time / (std::uint64_t{what.seconds} * runs.size())) + " of " +
             with_commas(static_cast<std::uint64_t>(what.rate)) + " a second";
      const std::uint64_t failed = all.wrong_status + all.wrong_content + all.lost;
      out += static_cast<double>(all.done_in_time + failed) < held
                 ? ", so the times grow with the length of the run.\n"
                 : ".\n";
    }
    out += "A time counts from the moment that a request was due. Of it the tool itself took P50 " +
           time_text(all.lateness.within(500)) + ", P99 " + time_text(all.lateness.within(990)) +
           ".\n";
    if (all.lateness.within(500).time * 10 > all.latency.within(500).time ||
        all.lateness.within(990).time * 10 > all.latency.within(990).time)
      out += "That is over a tenth: these times are the tool's as much as the server's.\n";
  } else {
    out += "The server had all that it could do, so these are the times of a full server. --rate "
           "shows those at a set load.\n";
  }
  const double busy = static_cast<double>(all.computed.ns) /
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
  return out;
}

} // namespace load
