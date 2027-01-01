// What --result keeps of the runs: one file of JSON, with all that a person needs later to believe
// its numbers or to doubt them, and the histograms whole. ../compare.py reads it: change both.
//
// No value of a --header is in it (one can be a password), nor the query of an address, nor the
// name of a computer.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/json/json.hpp>

#include "computer.hpp"
#include "histogram.hpp"
#include "options.hpp"
#include "report.hpp"
#include "tally.hpp"

namespace load::kept {

// A histogram. A time is in the first step whose `up_to_ns` it does not exceed. Two add up step by
// step.
struct times {
  std::vector<std::int64_t> up_to_ns;
  std::vector<std::uint64_t> counts;
  std::int64_t most_ns = 0;
  std::optional<std::int64_t> unfinished_from_ns; // from this step on a time may be longer
  static constexpr auto json = vtr::json::members();
};
[[nodiscard]] times of(const histogram& all);

// From what a program was made, as ../built.py notes it beside the program; empty: not known.
struct origin {
  std::string sources;                // the hash of a server's
  std::string commit;                 // that was checked out
  std::optional<bool> changed;        // files of the commit had been changed
  std::vector<std::string> compilers; // each with its version, and what it was told
  static constexpr auto json = vtr::json::members(vtr::json::or_default(
      &origin::sources, &origin::commit, &origin::changed, &origin::compilers));
};
// The note in this file; all empty when there is none, or it cannot be read.
[[nodiscard]] origin origin_in(const std::string& file);

struct program {
  std::string name;
  origin made_from;
  std::size_t processors = 0; // that it was given
  std::size_t threads = 0;
  std::string runs_on;                // which processors, "0-3"
  std::string start;                  // server_process::start(): one start has one of these
  std::vector<std::string> arguments; // with the program: arguments_to_keep()
  static constexpr auto json = vtr::json::members();
};

// The shop's databases before the first run, by ../database.py.
struct databases {
  std::string runs_on;             // which processors, "12,14"; empty: they were not seen
  std::string postgres, memcached; // their versions
  std::string contract, data; // the version of ../contract.md, and what the data were made from
  std::string began;          // when this copy of the data was started, in UTC
  std::uint64_t bytes = 0;
  std::uint64_t new_orders = 0, cold_used = 0; // what earlier runs had done to the fresh copy
  std::uint64_t cold = 0;                      // the sessions that no cache has, those included
  static constexpr auto json = vtr::json::members();
};

struct settings {
  std::string address; // address_to_keep()
  std::string protocol;
  bool tls = false;
  std::string scenario; // empty: the page at `address`
  std::uint32_t count = 0;
  std::size_t connections = 0, addresses = 0, at_once = 0;
  double rate = 0;                         // requests a second; 0: as many as are answered
  std::optional<std::uint32_t> server_cpu; // percent, for which the rate was found
  std::uint32_t seconds = 0;
  std::uint32_t warm_up_seconds = 0; // as asked for
  std::uint32_t warmed_up_in = 0;    // that it took, until the server was steady
  std::vector<std::string> headers;  // their names
  static constexpr auto json = vtr::json::members();
};

struct call {
  std::string name;
  std::uint64_t done_in_time = 0, not_right = 0;
  times latency;
  static constexpr auto json = vtr::json::members();
};

// A part of a long run (course.hpp), all of one length: the requests in it, and what the server
// and the shop's databases used in it and held at its end, when they were seen.
struct piece {
  std::uint64_t done = 0, wrong = 0;
  std::int64_t p50_ns = 0, p99_ns = 0;
  std::optional<double> server_processors;
  std::optional<std::uint64_t> server_memory, server_files, server_threads;
  std::optional<double> databases_processors;
  std::optional<std::uint64_t> databases_memory;
  // Of the time in which their threads wanted a processor, how much they stood in line for one.
  std::optional<double> server_in_line, tool_in_line;
  static constexpr auto json = vtr::json::members();
};

// What a machine did between two looks at it, `seconds` apart within the measured time.
struct machine_run {
  double seconds = 0;
  std::uint64_t frames_between_cores = 0;
  std::vector<core_work> cores; // core 0 first; its connections at the second look
  static constexpr auto json = vtr::json::members();
};

// The counts are tally's.
struct run {
  std::uint64_t asked = 0, right = 0, done_in_time = 0, due_in_time = 0, ended_in_time = 0;
  std::uint64_t went_wrong = 0, idle_lost = 0, unanswered = 0, new_connections = 0;
  std::uint64_t not_open = 0;
  double rest_seconds = 0;
  std::optional<double> server_share, server_busiest_thread; // from 0 to 1, when they are known
  std::vector<double> server_cores; // the same of each core of a machine, core 0 first; else empty
  std::optional<machine_run> server_did; // of a machine that tells it
  // The lowest and the highest port of this computer that a connection of the run had; not by QUIC.
  std::optional<std::uint16_t> first_port, last_port;
  // Of the shop: those that were new to its cache, and those that the server put there.
  std::optional<std::uint64_t> new_sessions, cached_sessions;
  // What the server held at the end (holding), when it was seen.
  std::optional<std::uint64_t> server_memory, server_files;
  std::optional<double> databases_share, databases_busiest_thread; // when they were seen
  times latency;
  times tool_late;
  std::vector<call> calls;
  std::vector<piece> course; // of a long run, one after the other; else empty
  static constexpr auto json = vtr::json::members();
};

// How busy this program was when it kept a share from being reached. The parts of the time are from
// 0 to 1.
struct busy_tool {
  double threads = 0;        // all its threads that make the load, together
  double busiest_thread = 0; // the one that computed most
  double rate = 0;           // the most right answers a second, in the looks without a set rate
  double server_share = 0;   // the largest that the server had
  static constexpr auto json = vtr::json::members();
};

// All runs of one load, or why there are none.
struct load_runs {
  settings asked;
  std::string missing;
  // An answer was wrong, or the databases do not have the work, or had an easier one than usual:
  // these are not the numbers of a server that does what it is asked for.
  bool failed = false;
  std::string full;                // name_of(who_was_full())
  std::vector<std::string> doubts; // flaws()
  std::string report;              // what the person read, but for the address
  std::vector<run> runs;
  // Of a run after those that ended before its time, by the server or by the person: why, and its
  // pieces until then. Then this load has failed.
  std::string ended;
  std::vector<piece> until_then;
  // At a share, with --seconds-at-most: how far it moves by itself from one second to the next, as
  // steady_rate::spread. ../share_cell.py judges by it.
  std::optional<double> share_moves;
  // At a share that was not reached since this program was busy; ../share_cell.py judges by it.
  std::optional<busy_tool> tool_was_busy;
  static constexpr auto json = vtr::json::members();
};

struct file {
  std::string format = "vtr load result 3";
  std::string began; // in UTC, as 2027-01-05T10:20:30Z
  computer on;
  program tool, server;          // the server's name is empty when nobody here can see it
  std::optional<databases> shop; // for a scenario that is the shop's
  std::vector<load_runs> loads;
  static constexpr auto json = vtr::json::members();
};

// The address without its query, for which "?..." stands, since a key can be in it. A server that
// is asked for by any other name than this computer's own ones is "localhost" when it was seen
// here, and else "another computer".
[[nodiscard]] std::string address_to_keep(const target& to, bool seen_here);

[[nodiscard]] load_runs of(const options& what, std::size_t threads, std::span<const tally> runs,
                           const server_use& server, std::string report,
                           std::vector<std::string> doubts);
// With a run that ended before its time (load_runs::ended), of which there are these pieces.
void add_broken(load_runs& to, std::string why, const tally& seen, const course& its);

// A file that is to be there after the runs, and is made sure of before them.
class place {
public:
  // Throws: std::runtime_error, with a line for the person, when there is such a file already, or
  // none can be made there.
  explicit place(std::string name);
  place(const place&) = delete;
  place& operator=(const place&) = delete;
  ~place(); // without keep() nothing is left

  // Throws: std::runtime_error, as the constructor, when the file cannot be written.
  void keep(const file& all);

private:
  void refuse_a_second() const;

  std::string name_;
  std::filesystem::path part_; // where it is written first
};

} // namespace load::kept
