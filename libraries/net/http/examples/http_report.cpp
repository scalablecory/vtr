// Sends a report of as many rows as asked for, made as it is sent: the server holds a
// buffer of it at a time, and a client that reads slowly slows the making. Serves on
// 127.0.0.1, port 8080 or the one given; ends with Ctrl-C.
// Try: curl 'http://127.0.0.1:8080/report?rows=1000000'
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <print>
#include <string_view>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/legacy.hpp>

// guide: report
// The number after `rows=` in a target such as "/report?rows=20", if it is one.
std::optional<std::uint64_t> rows_asked(std::string_view target) {
  constexpr std::string_view prefix = "/report?rows=";
  if (!target.starts_with(prefix))
    return std::nullopt;
  const std::string_view digits = target.substr(prefix.size());
  std::uint64_t rows = 0;
  const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), rows);
  if (ec != std::errc{} || end != digits.data() + digits.size())
    return std::nullopt;
  return rows;
}

struct report {
  static constexpr std::uint64_t most_rows = 10'000'000; // over 200 MB: a stranger chooses

  template <class Body, class Out>
  vtr::task<void> stream(const vtr::http::request_head& request, Body&, Out& out) {
    const std::optional<std::uint64_t> rows = rows_asked(request.target);
    // A HEAD gets the head a GET would: the server sends no body for it.
    const bool asking = request.method == "GET" || request.method == "HEAD";
    if (!asking || !rows || *rows > most_rows) {
      out.status = 400;
      (void)co_await out.write("ask for /report?rows=N, N up to 10000000\n");
      co_return;
    }
    out.content_type = "text/csv";
    if (request.method == "HEAD")
      co_return; // the head alone: no rows are made
    std::uint64_t sent = 0;
    for (; sent < *rows; ++sent) {
      char line[64];
      const int n = std::snprintf(line, sizeof line, "%llu,sensor-%llu,%llu.%llu\n",
                                  static_cast<unsigned long long>(sent),
                                  static_cast<unsigned long long>(sent % 16),
                                  static_cast<unsigned long long>(15 + sent % 10),
                                  static_cast<unsigned long long>(sent % 7));
      // Waits while a full buffer goes out, up to `write_timeout` (30 s) for each; false
      // once the client is gone, has read nothing for that long, or no buffer was free.
      if (!co_await out.write(std::string_view(line, static_cast<std::size_t>(n))))
        break;
    }
    bool whole = false;
    if (sent == *rows)
      whole = co_await out.finish(); // the last chunk, so the client knows it has it all
    std::println("report: {} of {} rows{}", sent, *rows, whole ? "" : ", not delivered");
    std::fflush(stdout);
  }
};
// guide: end

int main(int argc, char** argv) {
  std::uint16_t port = 8080;
  if (argc > 1) {
    const char* end = argv[1] + std::strlen(argv[1]);
    const auto [last, ec] = std::from_chars(argv[1], end, port);
    if (ec != std::errc{} || last != end) { // all digits, and in range
      std::println(stderr, "{} is no port", argv[1]);
      return 1;
    }
  }
  vtr::uring::ring ring;
  if (!ring.init()) {
    std::println(stderr, "no io_uring here");
    return 1;
  }
  auto listener =
      vtr::uring::legacy::listen(ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port});
  if (!listener) {
    std::println(stderr, "cannot listen on port {}", port);
    return 1;
  }
  std::println("http://127.0.0.1:{}/report?rows=20", listener->local_endpoint().port());
  std::fflush(stdout);

  vtr::uring::monotonic_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> requests{16384};
  vtr::paged_buffer_pool<> answers{4096};
  const vtr::http::server_config config;
  vtr::http::server_stats stats;
  vtr::io::cancel_source stop;
  report reports;
  constexpr unsigned connections = 64;
  vtr::exec::run(executor,
                 vtr::http::serve(*listener, executor, executor, requests, answers, reports, config,
                                  stats, connections, stop.token()),
                 ring);
}
