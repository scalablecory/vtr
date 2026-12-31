#include "report.hpp"
#include "secure.hpp"
#include "steady_rate.hpp"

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
// From this one on it is what limits them, when the server is not full: that is full_server's too,
// so that neither is called full at less than the other.
constexpr double full_tool = full_server;
// Behind the number of requests whose connection ended after an idle time.
constexpr const char* perhaps_dropped = " perhaps dropped";
constexpr const char* perhaps_lost = " perhaps lost by the server";
// The flaw by which compare.py knows it too (STOOD).
constexpr std::string_view tool_stood_still = "the tool stood still";

std::string padded(std::string text, std::size_t width) {
  return text.size() < width ? std::string(width - text.size(), ' ') + text : text;
}

std::uint64_t a_second(const options& what, std::uint64_t in_time) {
  return (in_time + what.seconds / 2) / what.seconds;
}

double mean(double a, double b) { return a / 2 + b / 2; }
std::uint64_t mean(std::uint64_t a, std::uint64_t b) { return (a + b) / 2; }
histogram::reading mean(const histogram::reading& a, const histogram::reading& b) {
  return {vtr::time::nanoseconds((a.time.ns + b.time.ns) / 2), a.at_least || b.at_least,
          a.at_most || b.at_most};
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

row times(std::string_view name, std::vector<histogram::reading> of_each) {
  const auto shorter = [](const auto& a, const auto& b) { return a.time < b.time; };
  std::sort(of_each.begin(), of_each.end(), shorter);
  // One that may be shorter may belong below those before it.
  for (std::size_t i = of_each.size() - 1; i-- > 0;)
    of_each[i].at_most |= of_each[i + 1].at_most;
  row out{name, {}};
  for (const auto& value : of_runs(std::move(of_each), shorter))
    out.cells.push_back(time_text(value));
  return out;
}

// The P50, P90 or P99 of the runs. When the tool `stood` still for long enough to be the P99, that
// is no more than an upper limit.
row times(std::string_view name, std::span<const tally> runs, std::uint32_t place, bool stood) {
  std::vector<histogram::reading> values;
  for (const tally& each : runs) {
    values.push_back(of_the_server(each.latency, each.lateness, place));
    if (stood && place == 990 && !values.back().at_least)
      values.back().at_most = true;
  }
  return times(name, std::move(values));
}

// How often it was, when that is more than once for some of so many requests.
std::string in_all(std::uint64_t times, std::uint64_t requests) {
  return times > requests ? ", " + with_commas(times) + " times in all" : "";
}

std::string share(std::uint64_t part, std::uint64_t whole) {
  const double percent = 100.0 * static_cast<double>(part) / static_cast<double>(whole);
  std::array<char, 32> text;
  if (percent < 0.01)
    return "under 0.01 %";
  std::snprintf(text.data(), text.size(), percent < 1 ? "%.2f %%" : "%.1f %%", percent);
  return text.data();
}

// What went wrong, a line for each kind. In a scenario the right answer is known beforehand.
void add_failures(std::string& out, const tally& all, bool mix) {
  const std::string first = mix ? "the right one has" : "the first answer had";
  const auto line = [&](std::uint64_t count, std::string_view what) {
    if (count != 0)
      out += with_commas(count) + (count == 1 ? " request (" : " requests (") +
             share(count, all.asked) + ") " + std::string(what) + "\n";
  };
  line(all.wrong_status, "got another status than " + first + ", as " +
                             std::to_string(all.other_status) + ", and do not count as done.");
  if (all.wrong_status != 0 && all.other_status == 503)
    out += "503 is a server's word for too much: it may take fewer --connections.\n";
  line(all.wrong_content,
       mix ? "got another content than " + first + ", and do not count as done."
           : "got a content of another length than " + first + ", and do not count as done.");
  line(all.changed, "got another content than the first answer had, and do not count as done.");
  line(all.malformed, "got an answer that breaks the rules of the protocol, or has a head over "
                      "16 KB, and do not count as done.");
  line(all.lost, "got lost with their connection, and do not count as done.");
  line(all.cut_off, "were ended by the server without a whole answer, on a connection that went "
                    "on, and do not count as done.");
  if (!all.reset_with.empty())
    out += "The server's reason, the last time: " + std::string(all.reset_with) + ".\n";
  line(all.refused_requests, "were refused by the server before it had begun with them" +
                                 in_all(all.refused, all.refused_requests) +
                                 ". They were sent again, after a pause when it refused one after "
                                 "another, and all that is in the times above.");
  line(all.dropped_requests, "were dropped" + in_all(all.dropped, all.dropped_requests) +
                                 ": the server ended the connection without a word and without an "
                                 "answer. They were sent again, and the time of all tries is in "
                                 "the times above.");
  line(all.sent_again_requests, "were sent again" +
                                    in_all(all.sent_again, all.sent_again_requests) +
                                    ", as the server had said that it ends the connection. That "
                                    "is ordinary.");
  if (all.broken_off != 0)
    out += with_commas(all.broken_off) +
           (all.broken_off == 1 ? " connection was" : " connections were") +
           " ended by the server with an error: " + std::string(all.broken_off_with) + ".\n";
  if (all.broke_rules != 0)
    out += with_commas(all.broke_rules) +
           (all.broke_rules == 1 ? " connection was" : " connections were") +
           " ended by this program, since the server broke a rule: " + std::string(all.broke_rule) +
           ".\n";
  line(all.thrown_back_requests, "were thrown back by that" +
                                     in_all(all.thrown_back, all.thrown_back_requests) +
                                     ". They were sent again, and the time of all tries is in the "
                                     "times above.");
  line(all.idle_requests,
       "were sent again: their connection ended just after it had been idle for 100 ms or longer. "
       "The server ends such connections by itself, or it dropped the request: this program "
       "cannot tell.");
  line(
      all.idle_lost,
      "that change something got lost with a connection that ended just after it had been idle for "
      "100 ms or longer, and do not count as done. The server ends such connections by itself, or "
      "it dropped the request: this program cannot tell, and does not send such a request twice.");
  const auto seconds = [](vtr::time::duration time) {
    return std::to_string(time.ns / vtr::time::seconds(1).ns) + " seconds";
  };
  line(all.unanswered, all.rest_went_on
                           ? "had no answer " + seconds(waits_at_most) +
                                 " after the end, while others still got theirs. The wait so far "
                                 "is in the times above."
                           : "never had an answer: after the end this program waited until none "
                             "had come for " +
                                 seconds(quiet_ends) + ". The wait so far is in the times above.");
  if (all.rest >= vtr::time::seconds(1))
    out += "The last answer came " + time_text({all.rest, false}) +
           " after the end. What came after the end is in the times above, and not in the "
           "requests a second.\n";
  line(all.never_sent, "of these never got a stream: the server took no more at once on their "
                       "connection.");
  if (all.datagrams_lost != 0)
    out += with_commas(all.datagrams_lost) +
           (all.datagrams_lost == 1 ? " datagram" : " datagrams") +
           " of the server got lost in this program, which did not read them in time. The server "
           "had to send them again, so it can do more than the numbers above say.\n";
  if (all.failed_connects != 0)
    out += with_commas(all.failed_connects) + (all.failed_connects == 1 ? " time" : " times") +
           " the server did not take a connection. Why, the last time: " +
           std::string(all.not_taken_since) + ".\n";
  if (all.not_open != 0)
    out +=
        with_commas(all.not_open) + (all.not_open == 1 ? " connection was" : " connections were") +
        " not open when the load began: the server had not taken so many, also when it was asked "
        "again for some seconds.\n";
}

// What the numbers of the runs are weakened by.
struct doubts {
  tally all;
  double share = 0;   // the median, when it is known
  double busiest = 0; // of all runs
  bool rate_not_held = false;
  bool queued = false;   // the requests of a machine, as keeps_up() has it
  double tool_stood = 0; // the part of the time, when that is long enough to be the P99
  bool limits = false;   // the report has an upper limit: report() alone sets it
  bool share_moved = false;
  bool one_thread_full = false; // while the server's processors are not
  bool server_in_line = false;
  double tool_in_line = 0, tool_busy = 0; // parts of the time; 0: not much
  double databases = 0;                   // the median share, when it is known
  double databases_busiest = 0;           // of their threads, the same
  full_one full = full_one::nobody;
  std::optional<device_look> way = {}; // it was full in every run, and the machine was not
};

// A line for each call of a scenario, over all runs. One that nobody made has none.
void add_calls(std::string& out, const options& what, std::size_t runs, const tally& all) {
  if (all.calls.size() < 2)
    return;
  constexpr std::size_t name_width = 23;
  constexpr std::size_t cell_width = 11;
  out += "of these" + std::string(name_width - 8, ' ') + padded("a second", cell_width) +
         padded("P50", cell_width) + padded("P90", cell_width) + padded("P99", cell_width) + "\n";
  std::uint64_t told = 0; // without a right answer
  for (const call_tally& each : all.calls) {
    const std::uint64_t in_all_runs = std::uint64_t{what.seconds} * runs;
    if (each.done_in_time == 0 && each.not_right == 0)
      continue;
    out += std::string(each.name) +
           std::string(name_width - std::min(name_width, each.name.size()), ' ') +
           padded(with_commas((each.done_in_time + in_all_runs / 2) / in_all_runs), cell_width);
    for (const std::uint32_t place : {500U, 900U, 990U})
      out += padded(time_text(of_the_server(each.latency, all.lateness, place)), cell_width);
    if (each.not_right != 0)
      out += "    " + with_commas(each.not_right) + " without a right answer";
    out += "\n";
    told += each.not_right;
  }
  if (const std::uint64_t left = all.asked - all.right; left > told)
    out += with_commas(left - told) + (left - told == 1 ? " request" : " requests") +
           " never got a place on a connection, so nobody drew which call it would be: only the "
           "numbers of all calls together have that.\n";
  out += "\n";
}

// Whether the times and the requests are the server's own, and what else is in them.
void add_whose_times(std::string& out, const options& what, std::size_t runs, const doubts& in,
                     const server_use& server) {
  const tally& all = in.all;
  const std::string own =
      "P50 " + time_text(all.lateness.within(500)) + ", P99 " + time_text(all.lateness.within(990));
  if (in.tool_stood > 0)
    out += "For " + percent(in.tool_stood) + " of the time the tool itself stood still, at most " +
           time_text({all.stands.longest, false}) +
           " at once: what waited meanwhile is among the slowest answers, so the P99 is the "
           "tool's as much as the server's.\n";
  const std::string limits =
      !in.limits
          ? ""
          : "\"<\" before a time: the server was faster than that, and nobody can say by how "
            "much, since the tool's own delay is over half of it. Two servers cannot be "
            "told apart by such a time.\n";
  if (what.rate > 0) {
    const std::uint64_t all_seconds = std::uint64_t{what.seconds} * runs;
    if (in.rate_not_held)
      out += "The rate was not held: " + with_commas(all.due_in_time / all_seconds) +
             " requests were due a second, and " + with_commas(all.ended_in_time / all_seconds) +
             " ended, so the times grow with the length of the run.\n";
    out += "A time counts from the moment that a request was due. Of it the tool itself took at "
           "least " +
           own + ".\n" + limits;
    return;
  }
  if (in.limits)
    out += "Of these times the tool itself took at least " + own +
           ", so the server may be able to do more.\n" + limits;
  if (in.full == full_one::databases || in.full == full_one::tool)
    return; // add_who_was_full() says it
  const bool known = !server.shares.empty();
  if (known ? in.full == full_one::server : !in.limits)
    out += "The server had all that it could do, so these are the times of a full server. --rate "
           "or --server-cpu shows those at a set load.\n";
  else if (in.way)
    out += "The machine was not full: " + way_text(*in.way) + ".\n";
  else if (known && !in.limits && !in.server_in_line &&
           in.tool_busy == 0) // else a line of its own says why
    out += "The server's processors were not full: it waited for something else, as a disk or a "
           "database, or for more --connections.\n";
}

// What the system lost of what came for a server of HTTP/3.
void add_lost_datagrams(std::string& out, const options& what, const server_use& server) {
  if (what.speaks != protocol::http3)
    return;
  if (!server.datagrams_lost)
    out += "Whether datagrams for the server got lost is not known: this program sees that only of "
           "a server on the same Linux system.\n";
  else if (*server.datagrams_lost != 0)
    out += with_commas(*server.datagrams_lost) +
           (*server.datagrams_lost == 1 ? " datagram" : " datagrams") +
           " that came for the server found no more room in its sockets, and the system threw " +
           (*server.datagrams_lost == 1 ? "it" : "them") +
           " away. This program sent the same again after a while, and that wait is in the times "
           "above.\n";
}

course course_of(const server_use& server, std::size_t runs, std::size_t number) {
  return server.courses.size() == runs ? server.courses[number] : course{};
}

// So that a server that keeps its connections is not compared unawares with one that does not.
void add_new_connections(std::string& out, const tally& all, bool secure) {
  const std::uint64_t made = all.connected_in_time;
  if (made == 0)
    return;
  out += with_commas(made) + (made == 1 ? " new connection was" : " new connections were") +
         " made in the measured time" + (secure ? ", each with a TLS handshake" : "") + ", for " +
         with_commas(all.ended_in_time) +
         " requests. That is work of the server, and in the times of the requests that waited for "
         "it.\n";
}

// A run in which some connections had answers and others never one.
void add_silent(std::string& out, std::size_t connections, std::span<const tally> runs) {
  std::uint64_t most = 0;
  for (const tally& each : runs)
    if (each.right != 0)
      most = std::max(most, each.silent);
  if (most == 0 || most >= connections)
    return;
  const std::string served = std::to_string(connections - most);
  out += with_commas(most) + " of the " + with_commas(connections) +
         " connections never had an answer: the server seems to take no more than " + served +
         " at a time. Fewer would do: try --connections " + served + ".\n";
}

doubts doubts_of(const options& what, std::size_t threads, std::span<const tally> runs,
                 const server_use& server) {
  doubts out;
  for (const tally& each : runs)
    out.all.add(each);
  const tally& all = out.all;
  out.rate_not_held = what.rate > 0 && !held(all);
  out.queued = server.machine && what.rate > 0 && queued(all, what);
  // Then one request in a hundred waited for it. A P99 of twice its length has another reason. In
  // runs that were like others these parts were under 0.8 %, on a busy Windows too.
  const double stood = static_cast<double>(all.stands.together.ns) /
                       (1e9 * what.seconds * static_cast<double>(threads * runs.size()));
  if (stood >= 0.01 && all.stands.longest * 2 > all.latency.within(990).time)
    out.tool_stood = stood;
  if (!server.shares.empty()) {
    out.share = median(server.shares);
    if (!server.busiest.empty())
      out.busiest = *std::max_element(server.busiest.begin(), server.busiest.end());
    out.one_thread_full = out.busiest > full_thread && out.share < full_server;
    if (!what.server_cpu.empty()) {
      const double wanted = what.server_cpu.front() / 100.0;
      out.share_moved = std::abs(out.share - wanted) > share_may_move(wanted);
    }
  }
  out.server_in_line = server.in_line > much_in_line;
  const auto computed = static_cast<double>(all.used.computed.ns);
  const auto waited = static_cast<double>(all.used.in_line.ns);
  if (waited > much_in_line * (waited + computed))
    out.tool_in_line = waited / (waited + computed);
  const double busy = computed / (1e9 * what.seconds * static_cast<double>(threads * runs.size()));
  if (busy > busy_share)
    out.tool_busy = busy;
  if (!server.databases_shares.empty())
    out.databases = median(server.databases_shares);
  if (!server.databases_busiest.empty())
    out.databases_busiest = median(server.databases_busiest);
  if (!server.ways.empty() && server.ways.size() == runs.size() &&
      server.shares.size() == runs.size() && out.share <= full_server &&
      out.busiest <= full_thread && busy < full_tool &&
      static_cast<double>(all.busiest_thread.ns) < full_tool * 1e9 * what.seconds) {
    const device_look least = *std::ranges::min_element(server.ways, {}, &device_look::share);
    if (least.share > full_thread)
      out.way = least;
  }
  if (server.shares.empty() || (what.rate > 0 && !out.rate_not_held))
    return out;
  if (out.share >= full_server || out.one_thread_full)
    out.full = full_one::server;
  else if (out.databases >= full_server)
    out.full = full_one::databases;
  else if (out.tool_busy >= full_tool)
    out.full = full_one::tool;
  else // last, since that thread need not be one that the server waits for
    out.full = out.databases_busiest > full_thread ? full_one::databases : full_one::elsewhere;
  return out;
}

// That these numbers are not the server's, when another was full before it.
void add_who_was_full(std::string& out, const doubts& in, const server_use& server) {
  const std::string idle = whole_percent(std::max(0.0, 1 - in.share)) + " idle";
  if (in.full == full_one::databases && in.databases < full_server)
    out += "ONE THREAD OF THE DATABASES WAS FULL, AND THE SERVER HAD " + idle +
           ": it computed for " + whole_percent(in.databases_busiest) +
           " of the time, however idle their other processors were. memcached has few threads, and "
           "a connection to PostgreSQL has one. So these numbers may say what the databases can "
           "do, and not what the server can.\n";
  else if (in.full == full_one::databases)
    out +=
        "THE DATABASES WERE FULL, AND THE SERVER HAD " + idle + ": they computed for " +
        whole_percent(in.databases) + " of the time of " +
        processors_text(server.databases_processors) +
        ". So these numbers say what the databases can do, and nothing of what the server can.\n";
  else if (in.full == full_one::tool)
    out += "THIS PROGRAM WAS FULL, AND THE SERVER HAD " + idle +
           ": so these numbers say what this program can ask for, and nothing of what the server "
           "can do. Give it more --threads, and processors for them.\n";
  else if (in.databases >= full_server)
    out += "The databases were full too: they computed for " + whole_percent(in.databases) +
           " of the time of " + processors_text(server.databases_processors) +
           ", and the wait for them is in the times above.\n";
}

} // namespace

full_one who_was_full(const options& what, std::size_t threads, std::span<const tally> runs,
                      const server_use& server) {
  return doubts_of(what, threads, runs, server).full;
}

std::string_view name_of(full_one who) noexcept {
  constexpr std::array<std::string_view, 5> names = {"", "server", "databases", "tool",
                                                     "elsewhere"};
  return names[static_cast<std::size_t>(who)];
}

bool believable(vtr::time::duration computed, std::uint64_t requests,
                std::size_t at_once) noexcept {
  constexpr double least_ns = 1000;
  return static_cast<double>(computed.ns) * static_cast<double>(at_once) >=
         least_ns * static_cast<double>(requests);
}

bool line_is_why(double share, double in_line, double wanted) noexcept {
  const double waited = in_line < 1 ? share * in_line / (1 - in_line) : 1;
  return in_line > much_in_line && 2 * waited >= wanted - share;
}

std::string too_little_text() {
  return "the server's processes computed less than a microsecond for each request, so another "
         "process does its work. Name that one with --server-pid";
}

std::string said_late_text(std::uint32_t seconds) {
  return "the machine tells it itself, and its answers came too late for a run of " +
         std::to_string(seconds) + " s. A longer run or a warm-up before it helps";
}

std::string odd_processors_text(std::string_view server, std::size_t given, std::size_t all) {
  return std::string(server) + " was started on " + processors_text(given) +
         ", and its threads may run on " + std::to_string(all) +
         ": a library can choose for its own threads, as MsQuic does for HTTP/3. Say how many the "
         "server was given, as in --server-processors " +
         std::to_string(given);
}

std::string odd_status(std::uint16_t status) {
  if (status < 300)
    return "";
  const std::string begin = "The server answers with status " + std::to_string(status) + ". ";
  if (status == 401)
    return begin + "It wants a sign-in: --header \"Authorization: Bearer abc\" sends one along.\n";
  return begin + "Is it the right page?\n";
}

std::string whole_percent(double share) {
  std::array<char, 32> text;
  std::snprintf(text.data(), text.size(), "%.0f %%", share * 100);
  return text.data();
}

std::string percent(double share) {
  std::array<char, 32> text;
  std::snprintf(text.data(), text.size(), "%.1f %%", share * 100);
  return text.data();
}

std::optional<device_look> busiest_for_devices(std::span<const vtr::time::duration> before,
                                               std::span<const vtr::time::duration> after,
                                               vtr::time::duration between) {
  if (before.empty() || before.size() != after.size() || between.ns <= 0)
    return std::nullopt;
  device_look most;
  for (std::size_t i = 0; i < after.size(); ++i) {
    const double share =
        static_cast<double>(after[i].ns - before[i].ns) / static_cast<double>(between.ns);
    if (share > most.share)
      most = {static_cast<int>(i), std::min(share, 1.0)}; // the two were not read at one moment
  }
  return most;
}

limit what_stops(double wanted, const server_look& last, const server_look& most, double tool_busy,
                 const std::optional<device_look>& way, double tool_thread,
                 double at_most) noexcept {
  // A look varies by less than that. What a server can do is no reason for less than it did.
  const bool was_over = std::max(most.share, at_most) > wanted + 0.05;
  if (!was_over && most.busiest > full_thread && most.share <= full_server)
    return limit::thread;
  if (line_is_why(last.share, last.in_line, wanted))
    return limit::line;
  if (!was_over && most.share > full_server)
    return limit::processors;
  const bool tool_full = std::max(tool_busy, tool_thread) >= full_tool;
  if (way && !tool_full && way->share > full_thread && last.share <= full_server &&
      last.busiest <= full_thread)
    return limit::way;
  if (tool_full || tool_busy > busy_share)
    return limit::tool;
  return was_over ? limit::held_up : limit::elsewhere;
}

std::string full_text(std::uint32_t wanted, double share, std::size_t processors, limit why) {
  // To the decimal that is told, it has got there, and does not stay.
  const bool just = share * 100 + 0.05 >= wanted;
  return "  " + std::to_string(wanted) +
         (just ? " % is all that this server can use, so it does not stay there: it is full at "
               : " % is more than this server can use: it is full at ") +
         percent(share) + " of " + processors_text(processors) +
         (why == limit::thread ? ", since one of its threads computes all the time.\n" : ".\n");
}

std::string not_reached_text(double share, std::size_t processors, double rate, limit why,
                             const std::optional<core_look>& core, const std::string& others) {
  const std::string full =
      why != limit::thread ? "all full"
      : core ? "core " + std::to_string(core->number) + " full at " + percent(core->share)
             : "one of its threads full";
  return "not reached: at most " + percent(share) + " of " + processors_text(processors) + ", " +
         full + others + ", " + with_commas(static_cast<std::uint64_t>(rate)) +
         " requests a second";
}

std::string others_text(double tool_busy, const std::optional<device_look>& way) {
  return ", the load tool at " + percent(tool_busy) +
         (way ? ", Windows' processor " + std::to_string(way->number) + " at " +
                    percent(way->share) + " for devices"
              : "");
}

std::string core_text(const std::optional<core_look>& core) {
  return core ? ", core " + std::to_string(core->number) + " at " + percent(core->share) : "";
}

std::string way_text(const device_look& way) {
  return "the way to the machine was full (Windows' processor " + std::to_string(way.number) +
         " spent " + whole_percent(way.share) + " on the network)";
}

std::string not_by_way_text(const device_look& way, double rate, double share,
                            std::size_t processors, const std::optional<core_look>& core) {
  return "not reached: " + way_text(way) + " at " + with_commas(static_cast<std::uint64_t>(rate)) +
         " requests a second, the machine at " + percent(share) + " of " +
         processors_text(processors) + core_text(core);
}

bool nobody_was_full(limit why, const looked_at& at) noexcept {
  return why == limit::elsewhere && at.machine && at.processors > 1 &&
         at.scenario == "cached-queries" && at.way_known && at.at_most < at.wanted;
}

std::string nobody_full_text(const std::string& reached, std::size_t connections, double rate) {
  return "not reached: nobody was full: at most " + reached + ", with up to " +
         with_commas(connections) + " connections, " +
         with_commas(static_cast<std::uint64_t>(rate)) + " requests a second";
}

std::string held_up_text(std::uint32_t wanted, double share, std::size_t processors) {
  return "the server did not hold a rate for " + std::to_string(wanted) + " %, and it has used " +
         percent(share) + " of " + processors_text(processors) +
         " before. So it is not full: something held it up meanwhile, in it or on this computer. "
         "Measure again, and with more --connections when it is the same";
}

std::string rough_rate(double rate_of_a_point) {
  if (rate_of_a_point <= 0.1)
    return "";
  return "1 point of its CPU is " + whole_percent(rate_of_a_point) + " of the rate";
}

std::string processors_text(std::size_t count) {
  return with_commas(count) + (count == 1 ? " processor" : " processors");
}

std::vector<std::string> flaws(const options& what, std::size_t threads,
                               std::span<const tally> runs, const server_use& server) {
  const doubts in = doubts_of(what, threads, runs, server);
  std::vector<std::string> out;
  if (in.all.went_wrong() != 0)
    out.push_back(with_commas(in.all.went_wrong()) + " went wrong");
  if (in.all.idle_requests != 0)
    out.push_back(with_commas(in.all.idle_requests) + perhaps_dropped);
  if (in.all.idle_lost != 0)
    out.push_back(with_commas(in.all.idle_lost) + perhaps_lost);
  if (!server.not_kept.empty())
    out.push_back("the database does not have the work");
  if (!server.cache_doubt.empty())
    out.push_back("not the cache's usual work");
  if (in.all.unanswered != 0)
    out.push_back(with_commas(in.all.unanswered) + " unanswered");
  if (!server.before.steady)
    out.push_back("not warmed up");
  if (in.all.broken_off != 0)
    out.push_back("connections ended with an error");
  if (in.all.broke_rules != 0)
    out.push_back("the server broke a rule");
  if (in.all.least_at_once < what.at_once)
    out.push_back("at most " + with_commas(in.all.least_at_once) + " at once on a connection");
  if (in.rate_not_held)
    out.push_back("rate not held");
  if (in.share_moved)
    out.push_back("not the share asked for");
  if (in.one_thread_full)
    out.push_back("a thread of the server was full");
  if (in.server_in_line)
    out.push_back("the server stood in line");
  if (in.tool_in_line > 0)
    out.push_back("the tool stood in line");
  if (in.full == full_one::databases)
    out.push_back("the databases were full, and not the server");
  else if (in.databases >= full_server)
    out.push_back("the databases were full");
  if (in.full == full_one::tool)
    out.push_back("the tool was full, and not the server");
  else if (in.tool_busy > 0)
    out.push_back("the tool was busy");
  if (in.tool_stood > 0)
    out.emplace_back(tool_stood_still);
  if (in.all.datagrams_lost != 0)
    out.push_back("the tool lost datagrams");
  for (std::size_t i = 0; i < runs.size(); ++i)
    for (std::string& each : course_flaws(what.seconds, runs[i], course_of(server, runs.size(), i)))
      if (std::find(out.begin(), out.end(), each) == out.end())
        out.push_back(std::move(each));
  return out;
}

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
  const char* const sign = read.at_least ? "> " : read.at_most ? "< " : "";
  std::snprintf(text.data(), text.size(), "%s%.*f %s", sign, digits, value, units[which].name);
  return text.data();
}

std::string run_line(const options& what, std::size_t number, const tally& seen) {
  return "run " + std::to_string(number) + " of " + std::to_string(what.runs) + ": " +
         with_commas(a_second(what, seen.done_in_time)) + " requests a second, P50 " +
         time_text(of_the_server(seen.latency, seen.lateness, 500)) + ", P99 " +
         time_text(of_the_server(seen.latency, seen.lateness, 990)) +
         (seen.went_wrong() != 0 ? "; " + with_commas(seen.went_wrong()) + " went wrong" : "") +
         (seen.idle_requests != 0 ? "; " + with_commas(seen.idle_requests) + perhaps_dropped : "") +
         (seen.idle_lost != 0 ? "; " + with_commas(seen.idle_lost) + perhaps_lost : "") + "\n";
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

bool queued(const tally& all, const options& what) noexcept {
  const double places = static_cast<double>(what.connections) * static_cast<double>(what.at_once);
  return static_cast<double>(all.latency.within(500).time.ns) * what.rate > 1e9 * places;
}

bool few_wrong(const tally& seen) noexcept { return seen.went_wrong() * 50 <= seen.asked; }

bool keeps_up(const tally& seen, const options& what, bool machine) noexcept {
  return held(seen) && few_wrong(seen) && !(machine && queued(seen, what));
}

std::string unsound(const tally& seen, std::size_t connections) {
  const std::string of_all = " of the " + with_commas(connections) + " connections ";
  const std::string of_asked = " of the " + with_commas(seen.asked) + " requests of a look at it ";
  if (seen.done_in_time == 0)
    return "no right answer came in a look at it";
  if (seen.not_open != 0)
    return with_commas(seen.not_open) + of_all + "were not open when a look at it began";
  if (seen.silent != 0)
    return with_commas(seen.silent) + of_all + "never had an answer in a look at it";
  if (seen.unanswered != 0)
    return with_commas(seen.unanswered) + of_asked + "never had an answer";
  if (!few_wrong(seen))
    return with_commas(seen.went_wrong()) + of_asked + "went wrong";
  if (seen.broken_off != 0 || seen.broke_rules != 0)
    return "connections ended with an error in a look at it";
  return "";
}

namespace {

// What was asked for: the lines above a report's table.
std::string head_of(const options& what, std::size_t threads, const server_use& server) {
  std::string out =
      "\n" + what.to.address() + (what.mix.name.empty() ? "" : ", the scenario " + what.mix.name) +
      (what.mix.count != 0 ? " with " + std::to_string(what.mix.count) + " rows" : "") + "\n" +
      std::string(name_of(what.speaks)) +
      (what.to.secure                   ? " by TLS 1.3 with " + std::string(agreed_on)
       : what.speaks == protocol::http2 ? " without TLS (h2c)"
                                        : "") +
      ", " + with_commas(what.connections) +
      (what.connections == 1 ? " connection, " : " connections, ") + with_commas(what.at_once) +
      " at once on each, ";
  out += what.rate > 0 ? with_commas(static_cast<std::uint64_t>(what.rate)) + " requests a second"
                       : std::string("as many requests as are answered");
  if (!what.server_cpu.empty())
    out += " for " + std::to_string(what.server_cpu.front()) + " % of the server's processors";
  return out + "\n" + std::to_string(what.runs) + (what.runs == 1 ? " run of " : " runs of ") +
         std::to_string(what.seconds) + " s " +
         (server.before.seconds != 0
              ? "after " + std::to_string(server.before.seconds) + " s of warm-up, "
              : "without a warm-up, ") +
         std::to_string(threads) + (threads == 1 ? " thread makes" : " threads make") +
         " the load\n\n";
}

} // namespace

std::string report(const options& what, std::size_t threads, bool same_content,
                   std::span<const tally> runs, const server_use& server) {
  doubts in = doubts_of(what, threads, runs, server);
  const tally& all = in.all;
  const bool mix = !what.mix.name.empty();
  std::string out = head_of(what, threads, server);
  if (all.right == 0) {
    out += "No right answer came.\n";
    add_failures(out, all, mix);
    return out;
  }

  std::vector<row> rows;
  const auto rates = [&](std::string_view name, std::uint64_t tally::* in_time) {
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
  if (!server.shares.empty()) {
    const auto parts = [&](std::string_view name, const std::vector<double>& values) {
      row out_row{name, {}};
      for (const double value : of_runs(values, std::less<>()))
        out_row.cells.push_back(percent(value));
      rows.push_back(std::move(out_row));
    };
    parts("server's CPU", server.shares);
    if (!server.busiest.empty())
      parts("its busiest thread", server.busiest);
    if (!server.databases_shares.empty())
      parts("databases' CPU", server.databases_shares);
  }
  if (!server.holds.empty()) {
    std::vector<double> bytes;
    for (const holding& each : server.holds)
      bytes.push_back(static_cast<double>(each.memory));
    row out_row{"server's memory", {}};
    for (const double value : of_runs(std::move(bytes), std::less<>()))
      out_row.cells.push_back(size_text(value));
    rows.push_back(std::move(out_row));
  }
  rows.push_back(times("latency P50", runs, 500, false));
  rows.push_back(times("latency P90", runs, 900, false));
  rows.push_back(times("latency P99", runs, 990, in.tool_stood > 0));
  std::vector<histogram::reading> longest;
  for (const tally& each : runs)
    longest.push_back(each.latency.most());
  rows.push_back(times("latency maximum", std::move(longest)));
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
  add_calls(out, what, runs.size(), all);
  for (std::size_t i = 0; i < runs.size(); ++i)
    if (!runs[i].pieces.empty())
      out += (runs.size() > 1 ? "run " + std::to_string(i + 1) + "\n" : "") +
             course_text(what.seconds, runs[i], course_of(server, runs.size(), i)) + "\n";
  in.limits = out.find(" < ") != std::string::npos; // of time_text(), in any of the tables
  if (!server.growth_text.empty())
    out += server.growth_text + "\n";

  if (!server.not_kept.empty()) {
    out += "THE DATABASE DOES NOT HAVE THIS WORK, so these numbers are not the shop's:\n";
    for (const std::string& each : server.not_kept)
      out += "  " + each + "\n";
  }
  add_who_was_full(out, in, server);
  if (!server.cache_text.empty())
    out += server.cache_text + (server.cache_doubt.empty() ? "" : " " + server.cache_doubt) + "\n";
  if (all.waited_for_acts)
    out += "A request that changes something goes alone on its connection, as HTTP/1.1 wants it, "
           "and what was to go with it waited. That is in the times above, and with HTTP/2 or "
           "HTTP/3 nothing waits for that.\n";
  if (all.least_at_once < what.at_once)
    out += "The server took at least for a while no more than " + with_commas(all.least_at_once) +
           " requests at once on a connection, not " + with_commas(what.at_once) +
           ": the others waited for that, and it is in the times above. Fewer would not wait: "
           "give more --connections, and --at-once " +
           std::to_string(std::max<std::size_t>(all.least_at_once, 1)) + ".\n";
  if (!server.before.steady)
    out += "At the end of the warm-up the server's times or answers still changed from second to "
           "second, so these numbers may be others a minute later: a longer --warm-up shows it.\n";
  add_failures(out, all, mix);
  add_new_connections(out, all, what.to.secure);
  add_silent(out, what.connections, runs);
  add_lost_datagrams(out, what, server);
  add_whose_times(out, what, runs.size(), in, server);
  if (!server.unknown.empty())
    out += "How much the server computed is not known: " + server.unknown + ".\n";
  if (!server.shares.empty())
    out += "The server's CPU is what " + server.name + " computed, of the time of " +
           processors_text(server.processors) +
           (what.server_processors != 0 ? ", as --server-processors says."
                                        : ", on which it may run.") +
           " Its busiest thread is told of one processor: near 100 % its requests wait for that "
           "thread, however idle the other processors are.\n";
  if (server.machine)
    out += "It has no operating system, and says itself how long each of its cores computed: a "
           "core is what is called a thread here. What the hypervisor does for it, as to pass on "
           "its packets, nobody tells, and how much memory it has in use neither.\n";
  if (server.hidden != 0)
    out += "Beside it " + with_commas(server.hidden) +
           " more sockets listen there, of processes of another user, whose work is not in it.\n";
  if (in.one_thread_full)
    out += "One thread of the server computed for " + whole_percent(in.busiest) +
           " of the time: it is full, though the server's processors are not.\n";
  if (in.server_in_line)
    out += in_line_text(server.in_line) + ", so the times are longer than its own.\n";
  if (in.share_moved)
    out +=
        std::string("That is not the share that the rate was found for") +
        (in.queued ? ".\n" : ": the server's work for a request has changed since, or varies.\n");
  if (in.queued)
    out += "Requests came faster than connections were free again, and stood in a queue for them. "
           "So something was at its limit, whatever the share says: " +
           (in.way ? way_text(*in.way)
                   : "the machine, what it waits for, its host, the way to it or this program") +
           ".\n";
  if (in.tool_in_line > 0)
    out += "The tool's threads stood in line for a processor for " + percent(in.tool_in_line) +
           " of the time that they wanted one, and that is in the times above: stop other "
           "programs, or give the tool processors of its own with taskset.\n";
  if (in.tool_busy > 0)
    out += "The tool's threads were busy for " + whole_percent(in.tool_busy) +
           " of the time: the server may be able to do more.\n";
  if (!same_content)
    out += "The first two answers differed, so only the status of the others was checked.\n";
  if (all.page_changes)
    out += "The page changes: most answers had the status and the length of the first one, and "
           "other bytes. So only status and length were checked.\n";
  return out;
}

std::string missed_by_the_way(const options& what, std::size_t threads, std::span<const tally> runs,
                              const server_use& server) {
  const doubts in = doubts_of(what, threads, runs, server);
  const bool sound = std::ranges::all_of(runs, [&](const tally& each) {
    return unsound(each, what.connections).empty() && each.went_wrong() == 0;
  });
  if (!sound || !in.way || !in.queued || !(in.share_moved || in.rate_not_held) ||
      in.share >= what.server_cpu.front() / 100.0)
    return "";
  return not_by_way_text(*in.way,
                         static_cast<double>(in.all.done_in_time) /
                             (static_cast<double>(what.seconds) * static_cast<double>(runs.size())),
                         in.share, server.processors, std::nullopt);
}

std::string summary(const options& what, std::string_view server, std::size_t processors,
                    std::span<const share_result> all) {
  constexpr std::size_t width = 13;
  std::string out = "\nThe CPU that " + std::string(server) + " used, of " +
                    processors_text(processors) + "\n" +
                    "asked for      used    its busiest thread    requests a second" +
                    padded("P50", width) + padded("P90", width) + padded("P99", width) + "\n";
  for (const share_result& each : all) {
    out += padded(std::to_string(each.asked) + " %", 9);
    if (!each.missing.empty()) {
      out += "         -    " + each.missing + "\n";
      continue;
    }
    std::vector<std::uint64_t> rates;
    options its = what;
    its.seconds = each.seconds != 0 ? each.seconds : what.seconds;
    for (const tally& run : each.runs)
      rates.push_back(a_second(its, run.done_in_time));
    out += padded(percent(each.share), 10) + padded(percent(each.busiest), 22) +
           padded(with_commas(of_runs(std::move(rates), std::less<>()).front()), 21);
    const bool stood = std::ranges::find(each.flaws, tool_stood_still) != each.flaws.end();
    for (const std::uint32_t place : {500U, 900U, 990U})
      out += padded(times("", each.runs, place, stood).cells.front(), width);
    std::string_view between = "    ";
    if (each.connections != 0) {
      out += std::string(between) + "with " + with_commas(each.connections) + " connections";
      between = ", ";
    }
    for (const std::string& flaw : each.flaws) {
      out += std::string(between) + flaw;
      between = ", ";
    }
    out += "\n";
  }
  return out + "Two servers at the same share do not answer as many requests a second. To compare "
               "their times, measure both at one --rate as well.\n";
}

} // namespace load
