#include "course.hpp"
#include "report.hpp"
#include "trend.hpp"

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

constexpr allowed_rise may_rise = {.steady = 0.03, .late = 0.05};
// P99, which has a fiftieth of the requests that P50 has.
constexpr allowed_rise tail_may_rise = {.steady = 0.1, .late = 0.1};
constexpr double least_memory = 1e6; // bytes, and at least this part of what was there:
constexpr double least_memory_part = 0.01;
constexpr double a_few = 4; // files or threads: a library starts one now and then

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
std::string whole(double value) {
  return with_commas(static_cast<std::uint64_t>(std::lround(std::max(0.0, value))));
}

// The piece with the fewest answers.
struct slowest {
  std::size_t piece = 0;
  double usual = 0; // answers in a piece, the median
  bool few = false; // less than half of that, and not by chance
  bool any = false; // whether there is one: the run has pieces, and answers in them
};

struct found {
  // Of the server's work: nanoseconds between two answers, the times, and the processor time for
  // an answer, the server's and the databases'.
  trend gap, middle, tail, cost, databases_cost;
  trend memory, files, threads;
  slowest least;
  // The computer had other work, by the threads that stood in line for a processor: how much of
  // their time they did in the second quarter of the run and in the last. Nothing: it had none.
  std::optional<change> tool_waited, server_waited;
  [[nodiscard]] bool slower() const noexcept { return gap.up || middle.up || tail.up || cost.up; }
  [[nodiscard]] bool busy() const noexcept { return tool_waited || server_waited; }
};

struct quarters {
  double second = 0, last = 0; // the medians
};
quarters quarters_of(const std::vector<double>& each) {
  const auto size = static_cast<std::ptrdiff_t>(each.size() / 4);
  const auto second = each.end() - 3 * size;
  return {median({second, second + size}), median({each.end() - size, each.end()})};
}

template <class Value>
std::vector<double> of_each(std::size_t pieces, Value value) {
  std::vector<double> out(pieces);
  for (std::size_t i = 0; i < pieces; ++i)
    out[i] = static_cast<double>(value(i));
  return out;
}

slowest slowest_of(const tally& seen) {
  slowest out;
  const auto answers =
      of_each(seen.pieces.size(), [&](std::size_t i) { return seen.pieces[i].latency.count(); });
  if (answers.empty())
    return out;
  out.usual = median(answers);
  out.piece = static_cast<std::size_t>(std::ranges::min_element(answers) - answers.begin());
  out.any = out.usual > 0;
  // With few answers in a piece their number varies by its root.
  out.few = answers.size() >= least_pieces &&
            2 * answers[out.piece] + 10 * std::sqrt(out.usual) < out.usual;
  return out;
}

// Whether other programs had the processors. This program's threads wait for nobody else, so that
// they waited much is enough. The server's also wait for each other: there it has to become more,
// and not with the work for a request, since a server that gets slower fills its own line.
void look_for_others(found& out, std::size_t pieces, const course& its) {
  if (pieces < least_pieces)
    return;
  const auto line = [&](double course_look::* waited) {
    return quarters_of(of_each(pieces, [&](std::size_t i) { return its.looks[i].*waited; }));
  };
  const quarters tool = line(&course_look::tool_in_line);
  if (std::max(tool.second, tool.last) > much_in_line)
    out.tool_waited = change{tool.second, tool.last, false};
  const quarters server = line(&course_look::in_line);
  if (server.last - server.second > much_in_line && !out.cost.up)
    out.server_waited = change{server.second, server.last, false};
}

found look_for_changes(double seconds, const tally& seen, const course& its) {
  const std::size_t pieces = seen.pieces.size();
  found out;
  out.least = slowest_of(seen);
  if (pieces == 0 || (its.server && its.looks.size() != pieces))
    return out;
  const double length = 1e9 * seconds / static_cast<double>(pieces);
  const auto answers = [&](std::size_t i) { // a piece without one is a long gap, and no endless one
    return std::max(0.5, static_cast<double>(seen.pieces[i].latency.count()));
  };
  const auto within = [&](std::uint32_t place) {
    return of_each(pieces,
                   [&](std::size_t i) { return seen.pieces[i].latency.within(place).time.ns; });
  };
  out.gap = rose(of_each(pieces, [&](std::size_t i) { return length / answers(i); }), may_rise);
  // One that is mostly the tool's own delay says nothing of the server, also when it rises.
  if (!of_the_server(seen.latency, seen.lateness, 500).at_most)
    out.middle = rose(within(500), may_rise);
  if (!of_the_server(seen.latency, seen.lateness, 990).at_most)
    out.tail = rose(within(990), tail_may_rise);
  if (!its.server)
    return out;
  const auto cost = [&](double course_look::* busy) {
    return rose(
        of_each(pieces, [&](std::size_t i) { return its.looks[i].*busy * length / answers(i); }),
        may_rise);
  };
  out.cost = cost(&course_look::processors);
  look_for_others(out, pieces, its);
  if (its.databases)
    out.databases_cost = cost(&course_look::databases);
  out.memory = grows(of_each(pieces, [&](std::size_t i) { return its.looks[i].holds.memory; }),
                     least_memory, least_memory_part);
  out.files =
      grows(of_each(pieces, [&](std::size_t i) { return its.looks[i].holds.files; }), a_few, 0.01);
  out.threads =
      grows(of_each(pieces, [&](std::size_t i) { return its.looks[i].threads; }), a_few, 0.01);
  return out;
}

void add_table(std::string& out, double seconds, const tally& seen, const course& its) {
  const std::size_t each = std::max<std::size_t>(1, seen.pieces.size() / lines);
  const double length = seconds / static_cast<double>(seen.pieces.size());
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
  // A run that ended before its time has a last line of fewer pieces.
  for (std::size_t from = 0; from < seen.pieces.size(); from += each) {
    const std::size_t until = std::min(from + each, seen.pieces.size());
    const auto count = static_cast<double>(until - from);
    piece_tally sum;
    for (std::size_t i = from; i < until; ++i)
      sum.add(seen.pieces[i]);
    out += padded("to " + whole(length * static_cast<double>(until)) + " s", 12) +
           padded(whole(static_cast<double>(sum.latency.count()) / (length * count)), width);
    for (const std::uint32_t place : {500U, 990U})
      out += padded(sum.latency.count() == 0
                        ? "-"
                        : time_text(of_the_server(sum.latency, seen.lateness, place)),
                    width);
    if (wrong != 0)
      out += padded(with_commas(sum.wrong), width);
    if (its.server && its.looks.size() == seen.pieces.size()) {
      double processors = 0, databases = 0;
      for (std::size_t i = from; i < until; ++i) {
        processors += its.looks[i].processors / count;
        databases += its.looks[i].databases / count;
      }
      const course_look& last = its.looks[until - 1];
      out += padded(decimals(processors, 2), 8) + held(last);
      if (its.databases)
        out += padded(decimals(databases, 2), 15) + databases_held(last);
    }
    out += "\n";
  }
}

// "from 640 to 660 s".
std::string when(double length, std::size_t piece) {
  return "from " + whole(length * static_cast<double>(piece)) + " to " +
         whole(length * static_cast<double>(piece + 1)) + " s";
}

void add_slowest(std::string& out, double length, const tally& seen, const slowest& in) {
  if (!in.any)
    return;
  const histogram& its = seen.pieces[in.piece].latency;
  out += "The fewest answers came " + when(length, in.piece) + ": " +
         whole(static_cast<double>(its.count()) / length) + " a second";
  if (its.count() != 0)
    out += ", P99 " + time_text(of_the_server(its, seen.lateness, 990));
  out += ".";
  if (in.few)
    out +=
        " That is less than half of the usual " + whole(in.usual / length) +
        ": the server stood still for a while, or something else on this computer did not let it "
        "work.";
  out += "\n";
}

// "P50 from 1.20 ms to 2.00 ms".
std::string from_to(std::string_view name, const std::string& before, const std::string& after) {
  return std::string(name) + " from " + before + " to " + after;
}

std::string with_time(std::string_view name, const change& its) {
  return from_to(name, time_of(its.before), time_of(its.after));
}

// "A, B and C".
std::string listed(const std::vector<std::string>& each) {
  std::string out;
  for (std::size_t i = 0; i < each.size(); ++i)
    out += (i == 0 ? "" : i + 1 == each.size() ? " and " : ", ") + each[i];
  return out;
}

// "The answers ... to its end went A, B and C.", of those that rose in this way; else nothing.
void add_slower(std::string& out, const found& in, bool by_line) {
  std::vector<std::string> what_did;
  const auto rate = [](double ns) { return whole(1e9 / ns); };
  const auto add = [&](std::string_view name, const trend& its, auto text) {
    if (its.up && its.up->by_line == by_line)
      what_did.push_back(from_to(name, text(its.up->before), text(its.up->after)));
  };
  add("requests a second", in.gap, rate);
  add("P50", in.middle, time_of);
  add("P99", in.tail, time_of);
  add("the server's CPU for a request", in.cost, time_of);
  if (what_did.empty())
    return;
  // Not "the server": its databases, this program or another one can be why.
  out += by_line
             ? "The answers became slower all through the run. From its beginning to its end, "
               "by a line through its last three quarters, went "
             : "The answers became slower toward the end of the run. From its second quarter to "
               "its last went ";
  out += listed(what_did) + ".\n";
}

// Whose slowness it was, as far as one run can tell.
void add_whose(std::string& out, const found& in) {
  if (!in.busy()) {
    out += "Whether the server does that, a second run of the same load tells: of 100 steady runs "
           "up to 11 show it by chance.\n";
    return;
  }
  const bool tool = in.tool_waited.has_value();
  const change& waited = tool ? *in.tool_waited : *in.server_waited;
  out += "That says nothing of the server: the computer was busy with other programs. " +
         from_to(tool ? "This program's threads stood in line for a processor, as a part of the "
                        "time that they wanted one,"
                      : "The server's threads stood in line for a processor, as a part of the time "
                        "that they wanted one,",
                 percent(waited.before), percent(waited.after)) +
         ".\n";
}

// The run that tells whether something goes on.
std::string a_longer_run(double seconds) {
  return "--seconds " +
         std::to_string(std::lround(std::max(2 * long_enough_for_growth, 3 * seconds))) + " tells";
}

// What rose near the end alone. That is no doubt of what was measured until then.
void add_late(std::string& out, double seconds, const found& in) {
  std::vector<std::string> what_did;
  const auto add = [&](std::string_view name, const trend& its, auto text) {
    if (its.late)
      what_did.push_back(from_to(name, text(its.late->before), text(its.late->after)));
  };
  if (!in.busy()) {
    add("requests a second", in.gap, [](double ns) { return whole(1e9 / ns); });
    add("P50", in.middle, time_of);
    add("P99", in.tail, time_of);
    add("the server's CPU for a request", in.cost, time_of);
  }
  add("the server's memory where it was lowest", in.memory, size_text);
  add("its open files", in.files, whole);
  add("its threads", in.threads, whole);
  if (!what_did.empty())
    out += "Only late in the run went " + listed(what_did) +
           ". The run is too short to say whether that goes on: " + a_longer_run(seconds) + ".\n";
}

void add_growth(std::string& out, double seconds, const tally& seen, const found& in) {
  if (in.memory.up) {
    double requests = 0;
    for (const piece_tally& each : seen.pieces)
      requests += static_cast<double>(each.latency.count());
    const double grew = in.memory.up->after - in.memory.up->before;
    out += in.memory.fades ? "The server's memory grew, and less and less: "
                           : "The server's memory still grew at the end: ";
    out += from_to("where it was lowest it went", size_text(in.memory.up->before),
                   size_text(in.memory.up->after)) +
           " over the run, which is " + size_text(grew * 60 / seconds) + " a minute, or " +
           decimals(grew / std::max(1.0, requests), 1) + " bytes for each request.\n";
  }
  const auto count = [&](std::string_view name, const trend& its) {
    if (its.up)
      out += "The server's " + std::string(name) +
             (its.fades ? " became more, and less and less so: "
                        : " still grew in number at the end: ") +
             from_to("they went", whole(its.up->before), whole(its.up->after)) + ".\n";
  };
  count("open files", in.files);
  count("threads", in.threads);
  if (!in.memory.up && !in.files.up && !in.threads.up)
    return;
  out += "That can also be a server that fills its pools, or has not collected its garbage yet: " +
         a_longer_run(seconds) + ".\n";
}

// What the run says nothing of, though nothing was named.
void add_unseen(std::string& out, double seconds, const found& in) {
  constexpr double says_nothing = 0.5;
  std::string what;
  std::vector<std::string> unknown;
  const auto add = [&](const std::string& each) { what += (what.empty() ? "" : ", ") + each; };
  const auto slowdown = [&](const char* name, double unseen) {
    if (unseen > says_nothing)
      unknown.emplace_back(name);
    else if (unseen > 0)
      add(std::string(name) + " " + percent(unseen));
  };
  if (!in.slower()) {
    // Fewer requests, by the time between two answers.
    slowdown("requests a second", in.gap.unseen / (1 + in.gap.unseen));
    slowdown("P50", in.middle.unseen);
    slowdown("P99", in.tail.unseen);
    slowdown("the server's CPU for a request", in.cost.unseen);
  }
  if (!in.memory.up && in.memory.unseen > 0 && seconds >= long_enough_for_growth)
    add("the server's memory " + size_text(in.memory.unseen) + ", which is " +
        size_text(in.memory.unseen * 86'400 / seconds) + " a day");
  if (!what.empty())
    out += "A steady change of less than this over the whole run may have gone unseen: " + what +
           ".\n";
  if (!unknown.empty())
    out += "The run is too short, or varies too much, to tell a steady change of " +
           listed(unknown) + ".\n";
}

} // namespace

std::size_t pieces_of(std::uint32_t seconds) noexcept {
  return seconds < shortest ? 0 : std::min<std::size_t>(most_pieces, seconds / 10 * 10);
}

double end_of_piece(std::uint32_t seconds, std::size_t pieces, std::size_t number) noexcept {
  // Multiplied first: both are whole numbers then, and the last quotient is `seconds` itself.
  return static_cast<double>(seconds) * static_cast<double>(number) / static_cast<double>(pieces);
}

holding held_at_the_end(const course& its, const holding& last) {
  holding out = last;
  const std::size_t quarter = its.looks.size() / 4;
  if (!its.server || quarter == 0)
    return out;
  std::vector<double> memory;
  for (std::size_t i = its.looks.size() - quarter; i < its.looks.size(); ++i)
    memory.push_back(static_cast<double>(its.looks[i].holds.memory));
  out.memory = static_cast<std::uint64_t>(median(std::move(memory)));
  return out;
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

std::string ended_text(double there, double gone, const course& its) {
  std::string out = gone <= 0 ? "the server ended before the measured time began"
                              : "the server ended between " + whole(there) + " and " + whole(gone) +
                                    " s of the run";
  if (!its.looks.empty())
    out += ". " +
           from_to("Its memory went", size_text(static_cast<double>(its.first.holds.memory)),
                   size_text(static_cast<double>(its.looks.back().holds.memory))) +
           " by the last look before that, and " +
           from_to("its open files", with_commas(its.first.holds.files),
                   with_commas(its.looks.back().holds.files));
  return out;
}

std::string course_text(double seconds, const tally& seen, const course& its) {
  std::string out;
  if (seen.pieces.empty())
    return out;
  add_table(out, seconds, seen, its);
  const found in = look_for_changes(seconds, seen, its);
  add_slowest(out, seconds / static_cast<double>(seen.pieces.size()), seen, in.least);
  add_slower(out, in, true);
  add_slower(out, in, false);
  if (in.slower() && in.databases_cost.up && !in.busy())
    out += with_time("The databases' CPU for a request went", *in.databases_cost.up) +
           " in that time: they have more rows to look through, and the times may be theirs.\n";
  if (in.slower())
    add_whose(out, in);
  add_growth(out, seconds, seen, in);
  add_late(out, seconds, in);
  add_unseen(out, seconds, in);
  return out;
}

std::vector<std::string> course_flaws(double seconds, const tally& seen, const course& its) {
  if (seen.pieces.empty())
    return {};
  const found in = look_for_changes(seconds, seen, its);
  std::vector<std::string> out;
  if (in.least.few)
    out.push_back("hardly an answer " +
                  when(seconds / static_cast<double>(seen.pieces.size()), in.least.piece));
  if (in.slower())
    out.emplace_back(in.busy() ? "the computer was busy" : "the answers became slower");
  if (seconds < long_enough_for_growth)
    return out;
  const auto still = [](const trend& one) { return one.up && !one.fades; };
  if (still(in.memory))
    out.emplace_back("the server's memory still grew");
  if (still(in.files))
    out.emplace_back("the server's open files still grew");
  if (still(in.threads))
    out.emplace_back("the server's threads still grew");
  return out;
}

} // namespace load
