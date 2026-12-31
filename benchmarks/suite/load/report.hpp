// What the person who runs the tool reads: a table of the runs, and under it what makes its
// numbers less than they seem.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "course.hpp"
#include "histogram.hpp"
#include "options.hpp"
#include "tally.hpp"
#include "warm_up.hpp"

namespace load {

// "812,345".
[[nodiscard]] std::string with_commas(std::uint64_t value);
// A time with three digits that count, "7.42 ms"; "> 2.10 s" when the true one may be longer,
// and "< 7.42 ms" when it may be shorter.
[[nodiscard]] std::string time_text(histogram::reading read);

// The run's line while others are still to come: "run 1 of 3: ...".
[[nodiscard]] std::string run_line(const options& what, std::size_t number, const tally& seen);

// What a run's requests brought that memcached cannot have, how many sessions it was given and how
// often it was asked for one, and what else kept_work.hpp's cache_doubt() needs.
struct cache_use {
  std::uint64_t fresh = 0; // cold sessions (cold.hpp) that were sent, and sign-ins
  std::uint64_t stored = 0, asked = 0;
  std::uint64_t fresh_right = 0;   // of the fresh ones, those with a right answer
  std::uint64_t session_right = 0; // the right answers to requests with a session
  std::uint64_t warm = 0;          // the requests with a session that is no cold one
  std::uint64_t left_open = 0;     // of the run before, what the server may have done in this one
  std::uint64_t at_once = 0;       // the most requests on all connections together
};

// The processor of this computer that spent the largest part of its time for devices
// (time_for_devices()). Beside a machine that is asked over Hyper-V's switch it is the way there:
// one processor takes the packets.
struct device_look {
  int number = 0;
  double share = 0;
};

// What the server computed in the measured time of the runs, when the tool can see it, and what the
// shop's databases say of them.
struct server_use {
  std::string name = {};           // the program's
  std::size_t processors = 0;      // that it was given
  std::vector<double> shares = {}; // of their time, from 0 to 1, one for each run; none: not seen
  // Of the time in which its threads wanted a processor, the part in which another thread had it.
  double in_line = 0;
  // The part of the time for which the busiest of its threads computed: 1 is a full thread. One
  // for each run, where there are shares.
  std::vector<double> busiest = {};
  // Of a machine: the same of each of its cores, core 0 first. One for each run, as `busiest`.
  std::vector<std::vector<double>> cores = {};
  // What such a machine did between the two looks at it, and how many seconds these were apart. One
  // for each run in which it told that.
  std::vector<std::pair<double, machine_work>> did = {};
  std::size_t hidden = 0; // sockets that listen beside its own, of processes of other users
  // Why there are no shares, though the program is seen: too_little_text(), said_late_text() or
  // odd_processors_text(). Else empty.
  std::string unknown = {};
  warmth before = {};   // how its warm-up went, which came before the first run
  bool machine = false; // no program, but a machine: its threads are cores (machine_times.hpp)
  // Datagrams that came for a server of HTTP/3 in the measured times and for which its sockets had
  // no room (lost_between()); nothing: not known.
  std::optional<std::uint64_t> datagrams_lost = {};
  std::vector<cache_use> cache = {};      // one for each run of the shop
  std::string cache_text = {};            // of all runs; empty: not the shop
  std::string cache_doubt = {};           // kept_work.hpp's
  std::vector<std::string> not_kept = {}; // the same; then the runs have failed
  // What the server held at the end of each run; none: not seen.
  std::vector<holding> holds = {};
  std::vector<course> courses = {}; // one for each run, when the runs have pieces
  std::string growth_text = {};     // kept_work.hpp's, of such runs together
  // The processors on which the shop's databases may run, and the part of their time that the
  // databases computed, one for each run; none: not seen.
  std::size_t databases_processors = 0;
  std::vector<double> databases_shares = {};
  // As `busiest`, of the databases' threads; one for each share. A full one can be what the others
  // wait for though processors are idle: memcached has a few threads and no more.
  std::vector<double> databases_busiest = {};
  // Of a machine, on Windows: outcome::way of each run that has one.
  std::vector<device_look> ways = {};
};

// Over this part of standing in line the server's times are not its own.
inline constexpr double much_in_line = 0.05;
// A thread that is busy for this part of the time can do no more.
inline constexpr double full_thread = 0.9;
// Under this share of its processors a server is not full.
inline constexpr double full_server = 0.85;
// Whether so much computing can have been all the work for these requests. Without a pipeline each
// costs the server at least a call to read and one to write, which are more than a microsecond.
[[nodiscard]] bool believable(vtr::time::duration computed, std::uint64_t requests,
                              std::size_t at_once) noexcept;
// Whether standing in line kept a server from this share: with the processors for which it stood
// there it would have come at least half-way from `share` to `wanted`. A server that computes next
// to nothing stands in line for a large part of that, and has lost nothing by it.
[[nodiscard]] bool line_is_why(double share, double in_line, double wanted) noexcept;

// What the server computed in one look: its share, and of its threads the busiest and the line.
struct server_look {
  double share = 0, busiest = 0, in_line = 0;
};
// The busiest core of a machine, and the part of the time for which it computed.
struct core_look {
  int number = 0;
  double share = 0;
};
// By two readings, so far apart; nothing when either is not there.
[[nodiscard]] std::optional<device_look>
busiest_for_devices(std::span<const vtr::time::duration> before,
                    std::span<const vtr::time::duration> after, vtr::time::duration between);
// What kept a server from a share.
enum class limit : std::uint8_t {
  thread,     // one of its threads is full; more processors would change nothing
  line,       // it stood in line for its processors
  processors, // they are full
  way,        // a processor of Windows was full with what goes to the machine and comes from it
  tool,       // the tool's own threads were busy
  elsewhere,  // it waited for something that is no processor
  held_up,    // it did not hold a rate for a share that it had been far above before
  unsure,     // a look at a machine cannot be believed (unsound()): full_looks alone says it
};
// By the last look and the one with the largest share, and the part of the time for which the
// tool's threads were busy. A full thread comes first: it stands in line as well, a little, and
// no other program has to stop for it. A server whose largest share was clearly over the wanted one
// is never full at less. `way` is of the last look to a machine, when Windows told it: it is the
// reason when it was full, and neither the machine nor the tool was. For a machine `tool_thread` is
// how busy the busiest of the tool's threads was, and `at_most` its largest share of all looks.
[[nodiscard]] limit what_stops(double wanted, const server_look& last, const server_look& most,
                               double tool_busy, const std::optional<device_look>& way = {},
                               double tool_thread = 0, double at_most = 0) noexcept;
// Which of the programs that work together had no more to give, so that no more requests were
// answered. Only the server's own limit says what the server can do.
enum class full_one : std::uint8_t {
  nobody,    // the load was no more than was asked for, or the server is not seen
  server,    // its processors or one of its threads, whatever else was full
  databases, // the shop's
  tool,      // this program
  elsewhere, // none of the three: a disk, a lock, too few connections
};
[[nodiscard]] full_one who_was_full(const options& what, std::size_t threads,
                                    std::span<const tally> runs, const server_use& server);
// "server", "databases", "tool" and "elsewhere", as --result has them; empty for nobody.
[[nodiscard]] std::string_view name_of(full_one who) noexcept;
// "  75 % is more than this server can use:it is full at 24.6 % of 4 processors, ...", for one
// that is full at `share`.
[[nodiscard]] std::string full_text(std::uint32_t wanted, double share, std::size_t processors,
                                    limit why);
// "not reached: at most 24.6 % of 4 processors, core 0 full at 98.1 %, 8,028 requests a second": of
// the look with the largest share, for the summary and --result. `core` is the full thread of a
// machine, whose threads are its cores, and `others` (others_text()) stands behind it.
// suite_page.py (NOT_REACHED) knows it by its first words: a server that cannot is a result, and no
// fault of the measurement.
[[nodiscard]] std::string not_reached_text(double share, std::size_t processors, double rate,
                                           limit why, const std::optional<core_look>& core,
                                           const std::string& others = {});
// ", the load tool at 68.1 %, Windows' processor 5 at 86.0 % for devices": of a look at a machine,
// what else can have been near its limit. So who reads that it was full, or waited, sees how far
// these two were from it. Without the second when Windows did not tell it.
[[nodiscard]] std::string others_text(double tool_busy, const std::optional<device_look>& way);
// ", core 0 at 89.7 %", behind the most that a machine of several cores used: how near that core
// was to being called full (full_thread). Empty without one.
[[nodiscard]] std::string core_text(const std::optional<core_look>& core);
// "the way to the machine was full (Windows' processor 5 spent 98 % on the network)".
// suite_page.py (WAY_FULL) knows it by its words before the bracket.
[[nodiscard]] std::string way_text(const device_look& way);
// "not reached: the way ... on the network) at 94,055 requests a second, the machine at 78.2 % of 1
// processor": a result as not_reached_text() is, and of the same look. It says nothing of the most
// that the server can do.
[[nodiscard]] std::string not_by_way_text(const device_look& way, double rate, double share,
                                          std::size_t processors,
                                          const std::optional<core_look>& core);
// A server that waited for something else, after all looks at it.
struct looked_at {
  bool machine = false;
  std::size_t processors = 0;
  std::string_view scenario = {}; // that it was asked
  bool way_known = false;         // Windows told how busy its processors were for devices
  double wanted = 0, at_most = 0; // the share, and the largest that was seen
};
// Whether that is a result and no failed measurement: nobody was full, and nobody knows where the
// requests waited. So of a machine with several processors alone that never had the share, and when
// it was asked `cached-queries`, for which it calls no database that could be waited for.
[[nodiscard]] bool nobody_was_full(limit why, const looked_at& at) noexcept;
// "not reached: nobody was full: at most 42.9 % of 4 processors, ..., with up to 512 connections,
// 108,349 requests a second"; `reached` is what stands behind "at most". suite_page.py
// (NOBODY_FULL) knows it by its words.
[[nodiscard]] std::string nobody_full_text(const std::string& reached, std::size_t connections,
                                           double rate);
// For one that did not hold the rate, and that used `share` before (limit::held_up); without a
// stop.
[[nodiscard]] std::string held_up_text(std::uint32_t wanted, double share, std::size_t processors);
// What makes a found rate less exact, for the summary too; empty when a point of the server's
// processors is a small part of the rate (share_search::rate_of_a_point).
[[nodiscard]] std::string rough_rate(double rate_of_a_point);
// It computed less than so many requests can need: somebody else did.
[[nodiscard]] std::string too_little_text();
// A machine without an operating system told its work too late for a run of so many seconds
// (in_the_run() in machine_times.hpp).
[[nodiscard]] std::string said_late_text(std::uint32_t seconds);
// It was given so many processors at first or by its first thread, and its threads may run on
// others too.
[[nodiscard]] std::string odd_processors_text(std::string_view server, std::size_t given,
                                              std::size_t all);
// Before a run, when the right answer is one that a person may not have meant; else empty.
[[nodiscard]] std::string odd_status(std::uint16_t status);
// "27 %", and "27.4 %".
[[nodiscard]] std::string whole_percent(double share);
[[nodiscard]] std::string percent(double share);
// "1 processor", "4 processors".
[[nodiscard]] std::string processors_text(std::size_t count);
// "Its threads stood in line for a processor for 19 % of the time that they wanted one", without
// a stop.
[[nodiscard]] std::string in_line_text(double part);

// Whether as many requests ended in the measured time of these runs together as were due in it, in
// whatever way they ended. If not, more and more of them wait.
[[nodiscard]] bool held(const tally& all) noexcept;
// Whether the requests of `what`, which has a rate, typically waited for a connection to come free.
// So many can be under way at once, and at this rate each may take places / rate then: when half of
// them took longer, they came faster than the connections were free again.
[[nodiscard]] bool queued(const tally& all, const options& what) noexcept;
// Whether a server could go on so. One that refuses many is at its end, though it answers all at
// once.
//
// A `machine` could not when its requests queued either. The system counts all that a program
// computes, so one at its limit is seen to be full. A machine counts itself, and nobody sees its
// host's part or the way to it: one stood at 78 % while requests waited for 20 ms in a queue that
// held() does not see, since it did not grow. So the queue is measured, and no share is taken for
// a limit. It says that something is at its end, and not what: what_stops() asks for that, and a
// server that waits for its database queues as well.
[[nodiscard]] bool keeps_up(const tally& seen, const options& what, bool machine) noexcept;

// Why a look or a run cannot say what a machine is able to do; empty: it can. Not all answers came,
// one was wrong, or connections ended with an error.
[[nodiscard]] std::string unsound(const tally& seen, std::size_t connections);

// The middle one, or the mean of the two in the middle. There is at least one.
[[nodiscard]] double median(std::vector<double> values);

// The table of all runs, one tally for each. `threads` is what made the load, and
// `same_content` whether the answers' content was compared. With one value in what.server_cpu,
// what.rate was found for that share.
[[nodiscard]] std::string report(const options& what, std::size_t threads, bool same_content,
                                 std::span<const tally> runs, const server_use& server);

// What makes the numbers of these runs less than they seem, in a few words each: "rate not held".
// Each is told whole in report().
[[nodiscard]] std::vector<std::string> flaws(const options& what, std::size_t threads,
                                             std::span<const tally> runs, const server_use& server);

// Of runs at one share that stayed under it or did not hold the rate, with requests that queued:
// that the way to the machine was full, as not_by_way_text(). Empty when it was not, or nobody
// knows, when the share was reached, and when a run is unsound().
[[nodiscard]] std::string missed_by_the_way(const options& what, std::size_t threads,
                                            std::span<const tally> runs, const server_use& server);

// A set of runs at one share of the server's processors, or why there is none.
struct share_result {
  std::uint32_t asked = 0; // percent
  std::string missing;     // "full at 27 % of 4 processors"; then the rest is empty
  // The database does not have the work (server_use::not_kept). Of a machine also: an answer was
  // wrong, or its cache is in doubt.
  bool failed = false;
  bool by_way = false;         // `missing` is missed_by_the_way()
  bool ended = false;          // a run ended before its time, so nothing more can be measured
  double share = 0;            // that was measured, the median of the runs
  double busiest = 0;          // of its threads, the same
  std::uint32_t seconds = 0;   // that each run took; 0: as long as was asked for
  std::size_t connections = 0; // when it took more than were asked for; else 0
  std::vector<tally> runs;
  std::vector<std::string> flaws;
};
// The medians of several shares under each other. `server` is the program whose shares they are,
// of so many processors.
[[nodiscard]] std::string summary(const options& what, std::string_view server,
                                  std::size_t processors, std::span<const share_result> all);

} // namespace load
