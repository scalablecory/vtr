// The handler of http3_first.cpp and http3_test.cpp: a weather station's reading, and its
// log of as many rows as asked for, written as the client takes it. It is http2's guide's
// handler (libraries/net/http2/examples/station.hpp: change both), because one handler
// serves HTTP/1.1, HTTP/2 and HTTP/3 alike: `Body` and `Out` are each server's own types.
#pragma once

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/http/server.hpp>

// guide: station
struct station {
  static constexpr std::uint64_t most_rows = 1'000'000; // a stranger chooses the number

  // The number after "/log?rows=" in `target`, if it is one.
  static std::optional<std::uint64_t> rows_asked(std::string_view target) {
    constexpr std::string_view prefix = "/log?rows=";
    if (!target.starts_with(prefix))
      return std::nullopt;
    const std::string_view digits = target.substr(prefix.size());
    std::uint64_t rows = 0;
    const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), rows);
    if (ec != std::errc{} || end != digits.data() + digits.size() || rows > most_rows)
      return std::nullopt;
    return rows;
  }

  template <class Body, class Out>
  vtr::task<void> stream(const vtr::http::request_head& request, Body&, Out& out) {
    const bool head = request.method == "HEAD"; // the fields alone: the server drops a body
    if (!head && request.method != "GET") {
      out.status = 405;
      (void)out.add_field("allow", "GET, HEAD"); // false only for a name or value HTTP refuses
      co_return;
    }
    if (request.target == "/reading") {
      // False: the client reset the stream or went, or no memory was left for the response.
      (void)co_await out.write("21.4 C, 48 %, 1013 hPa\n");
      co_return;
    }
    const std::optional<std::uint64_t> rows = rows_asked(request.target);
    if (!rows) {
      out.status = 404;
      (void)co_await out.write("ask for /reading or /log?rows=N, N up to 1000000\n");
      co_return;
    }
    out.content_type = "text/csv";
    if (head)
      co_return;
    for (std::uint64_t row = 0; row < *rows; ++row) {
      char line[48];
      const int n = std::snprintf(
          line, sizeof line, "%llu,%llu.%llu\n", static_cast<unsigned long long>(row),
          static_cast<unsigned long long>(15 + row % 10), static_cast<unsigned long long>(row % 7));
      // Waits while the server holds more of this response than it lets wait (the client's
      // flow control holds it back); false once the client has reset the stream or gone,
      // has taken nothing for `write_timeout`, or no memory was left for the response.
      if (!co_await out.write(std::string_view(line, static_cast<std::size_t>(n))))
        co_return;
    }
  }
};
// guide: end
