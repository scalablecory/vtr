// What a person asked for on the command line, or why it cannot be done.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace load {

// A header field of a request.
struct header {
  std::string name, value;
};

// Where the requests go, taken apart from an address as a browser has it, and what they carry.
struct target {
  std::string host; // a name, or an address without brackets
  std::uint16_t port = 80;
  bool secure = false;         // https: TLS 1.3
  std::string authority;       // host and port as in the Host field
  std::string path = "/";      // with the query
  std::vector<header> headers; // beside the Host field
  // The whole address, as a browser shows it.
  [[nodiscard]] std::string address() const;
  // The bytes of one request of HTTP/1.1.
  [[nodiscard]] std::string request() const;
};

// One run or several, all the same.
struct options {
  target to;
  std::size_t connections = 64; // of all threads together
  std::size_t addresses = 1;    // of the server: the one it is named by, and those behind it
  std::size_t at_once = 1;      // requests on each connection
  double rate = 0;              // requests a second; 0: as many as the server answers
  // Shares of the server's processors, in percent; the rate for each is found. Then `rate` is 0.
  std::vector<std::uint32_t> server_cpu;
  std::vector<int> server_pid;       // the server's processes; none: whoever listens there
  std::size_t server_processors = 0; // that the server was given; 0: those that it may run on
  std::uint32_t seconds = 10;
  std::uint32_t warm_up = 2; // seconds before them, of each run
  std::uint32_t runs = 3;
  std::size_t threads = 0; // 0: threads_for() chooses
  std::string trust;       // a file of certificates, or one's fingerprint; empty: the system's
  bool elsewhere = false;  // the server may be on another computer
  bool help = false;
};

// Reads the words after the program's name. The error is a line for the person who typed them.
[[nodiscard]] std::expected<options, std::string> read_options(std::span<const char* const> words);

// How many threads make the load on a computer of which this process may use `processors`: what
// was asked for, else a quarter of them, and never more than there are connections.
[[nodiscard]] std::size_t threads_for(const options& what, std::size_t processors) noexcept;

// What `--help` prints.
[[nodiscard]] std::string_view help_text() noexcept;

} // namespace load
