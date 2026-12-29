#include "course.hpp"
#include "report.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <utility>

namespace load {
namespace {

constexpr std::uint32_t shortest = 20; // seconds: five pieces in a quarter
constexpr std::size_t most_pieces = 60;
constexpr std::size_t lines = 10;

constexpr double may_rise = 0.05;
constexpr double tail_may_rise = 0.1; // P99, which has a fiftieth of the requests that P50 has
constexpr double least_memory = 1e6;  // bytes, and at least this part of what was there:
constexpr double least_memory_part = 0.02;

std::string padded(std::string text, std::size_t width) {
  return text.size() < width ? std::string(width - text.size(), ' ') + text : text;
}
std::string decimals(double value, int digits) {
  std::array<char, 48> text;
  std::snprintf(text.data(), text.size(), "%.*f", digits, value);
  return text.data();
}
std::string time_of(double ns) {
  return time_text({vtr::time::nanoseconds(static_cast<std::int64_t>(ns)), false});
}

// The medians of the last three quarters.
std::array<double, 3> quarters(std::span<const double> each) {
  const std::size_t size = each.size() / 4;
  std::array<double, 3> out{};
  for (std::size_t i = 0; i < out.size(); ++i) {
    const auto its = each.subspan(each.size() - (3 - i) * size, size);
    out[i] = median({its.begin(), its.end()});
  }
  return out;
}
double most_of_second(std::span<const double> each) {
  const std::size_t size = each.size() / 4;
  const auto its = each.subspan(each.size() - 3 * size, size);
  return *std::max_element(its.begin(), its.end());
}

struct found {
  // Of the server's work: nanoseconds between two answers, the times, and the processor time for
  // an answer, the server's and the databases'.
  std::optional<change> gap, middle, tail, cost, databases_cost;
  std::optional<change> memory, files, threads;
  [[nodiscard]] bool slower() const noexcept { return gap || middle || tail || cost; }
};

template <class Value>
std::vector<double> of_each(std::size_t pieces, Value value) {
  std::vector<double> out(pieces);
  for (std::size_t i = 0; i < pieces; ++i)
    out[i] = static_cast<double>(value(i));
  return out;
}

double piece_ns(const options& what, const tally& seen) {
  return 1e9 * what.seconds / static_cast<double>(seen.pieces.size());
}

found look_for_changes(const options& what, const tally& seen, const course& its) {
  const std::size_t pieces = seen.pieces.size();
  found out;
  if (pieces < 4 || (its.server && its.looks.size() != pieces))
    return out;
  const double length = piece_ns(what, seen);
  const auto answers = [&](std::size_t i) { // a piece without one is a long gap, and no endless one
    return std::max(0.5, static_cast<double>(seen.pieces[i].latency.count()));
  };
  const auto within = [&](std::uint32_t place) {
    return of_each(pieces,
                   [&](std::size_t i) { return seen.pieces[i].latency.within(place).time.ns; });
  };
  out.gap = rose(of_each(pieces, [&](std::size_t i) { return length / answers(i); }), may_rise);
  out.middle = rose(within(500), may_rise);
  out.tail = rose(within(990), tail_may_rise);
  if (!its.server)
    return out;
  const auto cost = [&](double course_look::* busy) {
    return rose(
        of_each(pieces, [&](std::size_t i) { return its.looks[i].*busy * length / answers(i); }),
        may_rise);
  };
  out.cost = cost(&course_look::processors);
  if (its.databases)
    out.databases_cost = cost(&course_look::databases);
  const auto memory = of_each(pieces, [&](std::size_t i) { return its.looks[i].holds.memory; });
  out.memory = grows(memory, std::max(least_memory, least_memory_part * most_of_second(memory)));
  out.files = grows(of_each(pieces, [&](std::size_t i) { return its.looks[i].holds.files; }), 0.9);
  out.threads = grows(of_each(pieces, [&](std::size_t i) { return its.looks[i].threads; }), 0.9);
  return out;
}

void add_table(std::string& out, const options& what, const tally& seen, const course& its) {
  const std::size_t each = std::max<std::size_t>(1, seen.pieces.size() / lines);
  const std::uint64_t wrong = [&] {
    std::uint64_t all = 0;
    for (const piece_tally& one : seen.pieces)
      all += one.wrong;
    return all;
  }();
  constexpr std::size_t width = 11;
  out += "over the run" + padded("a second", width) + padded("P50", width) + padded("P99", width);
  if (wrong != 0)
    out += padded("wrong", width);
  if (its.server)
    out += padded("CPUs", 8) + padded("memory", width) + padded("files", 8) + padded("threads", 9);
  if (its.databases)
    out += "   databases' CPUs, memory";
  out += "\n";
  const auto held = [&](const course_look& at) {
    return padded(size_text(static_cast<double>(at.holds.memory)), width) +
           padded(with_commas(at.holds.files), 8) + padded(with_commas(at.threads), 9);
  };
  const auto databases_held = [&](const course_look& at) {
    return padded(size_text(static_cast<double>(at.databases_memory)), width);
  };
  if (its.server) {
    out += "at its begin" + std::string((wrong != 0 ? 4 : 3) * width + 8, ' ') + held(its.first);
    if (its.databases)
      out += std::string(15, ' ') + databases_held(its.first);
    out += "\n";
  }
  for (std::size_t from = 0; from + each <= seen.pieces.size(); from += each) {
    piece_tally sum;
    for (std::size_t i = from; i < from + each; ++i)
      sum.add(seen.pieces[i]);
    const double part = static_cast<double>(each) / static_cast<double>(seen.pieces.size());
    const double until =
        what.seconds * static_cast<double>(from + each) / static_cast<double>(seen.pieces.size());
    out += padded("to " + with_commas(static_cast<std::uint64_t>(std::lround(until))) + " s", 12) +
           padded(with_commas(static_cast<std::uint64_t>(std::lround(
                      static_cast<double>(sum.latency.count()) / (what.seconds * part)))),
                  width);
    for (const std::uint32_t place : {500U, 990U})
      out += padded(sum.latency.count() == 0 ? "-" : time_text(sum.latency.within(place)), width);
    if (wrong != 0)
      out += padded(with_commas(sum.wrong), width);
    if (its.server && its.looks.size() == seen.pieces.size()) {
      double processors = 0, databases = 0;
      for (std::size_t i = from; i < from + each; ++i) {
        processors += its.looks[i].processors / static_cast<double>(each);
        databases += its.looks[i].databases / static_cast<double>(each);
      }
      const course_look& last = its.looks[from + each - 1];
      out += padded(decimals(processors, 2), 8) + held(last);
      if (its.databases)
        out += padded(decimals(databases, 2), 15) + databases_held(last);
    }
    out += "\n";
  }
}

// "P50 from 1.20 ms to 2.00 ms".
std::string from_to(std::string_view name, const std::string& before, const std::string& after) {
  return std::string(name) + " from " + before + " to " + after;
}

void add_changes(std::string& out, const options& what, const tally& seen, const found& in) {
  const auto with_time = [](std::string_view name, const change& its) {
    return from_to(name, time_of(its.before), time_of(its.after));
  };
  if (in.slower()) {
    std::vector<std::string> what_did;
    if (in.gap)
      what_did.push_back(
          from_to("requests a second",
                  with_commas(static_cast<std::uint64_t>(std::lround(1e9 / in.gap->before))),
                  with_commas(static_cast<std::uint64_t>(std::lround(1e9 / in.gap->after)))));
    if (in.middle)
      what_did.push_back(with_time("P50", *in.middle));
    if (in.tail)
      what_did.push_back(with_time("P99", *in.tail));
    if (in.cost)
      what_did.push_back(with_time("the server's CPU for a request", *in.cost));
    // Not "the server": its databases, this program or another one can be why.
    out += "The answers became slower during the run. From its second quarter to its last went ";
    for (std::size_t i = 0; i < what_did.size(); ++i)
      out += (i == 0 ? "" : i + 1 == what_did.size() ? " and " : ", ") + what_did[i];
    out += ".";
    if (in.databases_cost)
      out += " So did " + with_time("the databases' CPU for a request", *in.databases_cost) +
             ": they have more rows to look through, and the times may be theirs.";
    out += "\n";
  }
  if (in.memory) {
    // Between the middles of the two quarters lies half of the run.
    double requests = 0;
    for (const piece_tally& each : seen.pieces)
      requests += static_cast<double>(each.latency.count()) / 2;
    const double grew = in.memory->after - in.memory->before;
    out += "The server's memory still grew at the end: between the second quarter and the last " +
           from_to("it went", size_text(in.memory->before), size_text(in.memory->after)) +
           ", which is " + size_text(grew * 120 / what.seconds) + " a minute, or " +
           decimals(grew / std::max(1.0, requests), 1) + " bytes for each request.\n";
  }
  const auto count = [&](std::string_view name, const std::optional<change>& its) {
    if (its)
      out += "The server's " + std::string(name) + " still grew in number at the end: " +
             from_to("they went", decimals(its->before, 0), decimals(its->after, 0)) + ".\n";
  };
  count("open files", in.files);
  count("threads", in.threads);
  if ((in.memory || in.files || in.threads) && what.seconds < long_enough_for_growth)
    out +=
        "In a run this short that can be a server that has not filled its pools yet: --seconds " +
        std::to_string(2 * long_enough_for_growth) + " tells.\n";
}

} // namespace

std::size_t pieces_of(std::uint32_t seconds) noexcept {
  return seconds < shortest ? 0 : std::min<std::size_t>(most_pieces, seconds / 10 * 10);
}

std::optional<change> rose(std::span<const double> each, double by) {
  const auto [before, between, after] = quarters(each);
  if (after <= most_of_second(each) || after <= before * (1 + by))
    return std::nullopt;
  return change{before, after};
}

std::optional<change> grows(std::span<const double> each, double least) {
  const auto [before, between, after] = quarters(each);
  if (after <= most_of_second(each) || after - before <= least ||
      2 * (after - between) < between - before)
    return std::nullopt;
  return change{before, after};
}

std::string size_text(double bytes) {
  constexpr std::array<std::pair<double, const char*>, 3> units = {
      {{1e3, " KB"}, {1e6, " MB"}, {1e9, " GB"}}};
  std::size_t which = 0;
  while (which + 1 < units.size() && bytes >= units[which + 1].first * 0.9995)
    ++which;
  const double value = bytes / units[which].first;
  return decimals(value, value < 9.995 ? 2 : value < 99.95 ? 1 : 0) + units[which].second;
}

std::string progress_text(const options& what, const progress& now, const course& its) {
  const auto whole = [](double value) {
    return with_commas(static_cast<std::uint64_t>(std::lround(value)));
  };
  std::string out = "  " + whole(now.until) + " of " + with_commas(what.seconds) +
                    " s: " + whole(static_cast<double>(now.answers) / now.part) +
                    " requests a second";
  if (now.answers != 0)
    out += ", " + time_of(static_cast<double>(now.waited_ns) / static_cast<double>(now.answers)) +
           " on average";
  if (its.server && !its.looks.empty())
    out +=
        ", and the server holds " + size_text(static_cast<double>(its.looks.back().holds.memory));
  return out + "\n";
}

std::string ended_text(double seconds, const course& its) {
  std::string out = "the server ended " +
                    with_commas(static_cast<std::uint64_t>(std::lround(seconds))) +
                    " s into the run, so there are no numbers";
  if (!its.looks.empty())
    out += ". " +
           from_to("Its memory went", size_text(static_cast<double>(its.first.holds.memory)),
                   size_text(static_cast<double>(its.looks.back().holds.memory))) +
           " by the last look before that, and " +
           from_to("its open files", with_commas(its.first.holds.files),
                   with_commas(its.looks.back().holds.files));
  return out;
}

std::string course_text(const options& what, const tally& seen, const course& its) {
  std::string out;
  if (seen.pieces.empty())
    return out;
  add_table(out, what, seen, its);
  add_changes(out, what, seen, look_for_changes(what, seen, its));
  return out;
}

std::vector<std::string> course_flaws(const options& what, const tally& seen, const course& its) {
  if (seen.pieces.empty())
    return {};
  const found in = look_for_changes(what, seen, its);
  std::vector<std::string> out;
  if (in.slower())
    out.emplace_back("the answers became slower");
  if (what.seconds < long_enough_for_growth)
    return out;
  if (in.memory)
    out.emplace_back("the server's memory still grew");
  if (in.files)
    out.emplace_back("the server's open files still grew");
  if (in.threads)
    out.emplace_back("the server's threads still grew");
  return out;
}

} // namespace load
