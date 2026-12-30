// What a person asked for on the command line, or why it cannot be done.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "scenario.hpp"
#include "target.hpp"

namespace load {

// Requests at once on a connection of HTTP/2 or HTTP/3 (contract.md, the table of limits).
inline constexpr std::size_t most_streams = 100;

// One run or several, all the same.
struct options {
  target to;
  protocol speaks = protocol::http1;
  scenario_choice mix;          // what is asked for; without a name the page at `to`
  std::size_t connections = 64; // of all threads together
  std::size_t addresses = 1;    // of the server: the one it is named by, and those behind it
  std::size_t at_once = 1;      // requests on each connection
  double rate = 0;              // requests a second; 0: as many as the server answers
  // Shares of the server's processors, in percent; the rate for each is found. Then `rate` is 0.
  std::vector<std::uint32_t> server_cpu;
  std::vector<int> server_pid;       // the server's processes; none: whoever listens there
  std::size_t server_processors = 0; // that the server was given; 0: those that it may run on
  std::uint32_t seconds = 10;
  // With server_cpu: how long a run gets at most when the server's share moves (steady_rate.hpp).
  // 0: each run lasts `seconds`.
  std::uint32_t seconds_at_most = 0;
  std::uint32_t warm_up = 15; // seconds at least before the first run (warm_up.hpp); 0: none
  std::uint32_t runs = 3;
  std::size_t threads = 0;      // 0: threads_for() chooses
  std::string trust;            // a file of certificates, or one's fingerprint; empty: the system's
  std::string result;           // a file for what was measured (result.hpp); empty: none
  bool elsewhere = false;       // the server may be on another computer
  bool built_elsewhere = false; // a server of the suite may be of other or unknown sources
  bool h3_to_machine = false;   // the server is a machine of Hyper-V (machine_windows.hpp)
  bool help = false;
};

// Reads the words after the program's name. The error is a line for the person who typed them.
[[nodiscard]] std::expected<options, std::string> read_options(std::span<const char* const> words);

// How many threads make the load on a computer of which this process may use `processors`: what
// was asked for, else a quarter of them, and never more than there are connections.
[[nodiscard]] std::size_t threads_for(const options& what, std::size_t processors) noexcept;

// What `--help` prints.
[[nodiscard]] std::string help_text();

} // namespace load
