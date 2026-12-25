// The handler of http_first.cpp and http_count_test.cpp: counts the lines and words of a
// text POSTed to /count as it arrives, so that no text is held whole.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/http/server.hpp>

struct word_counter {
  // Called for each request once its head is in; `body` gives the text in pieces as the
  // client sends it, `out` takes the answer.
  template <class Body, class Out>
  vtr::task<void> stream(const vtr::http::request_head& request, Body& body, Out& out) {
    if (request.method != "POST" || request.target != "/count") {
      out.status = 404;
      (void)co_await out.write("POST a text to /count\n"); // false: the client is gone
      co_return;
    }
    std::uint64_t bytes = 0, lines = 0, words = 0;
    bool in_word = false;
    for (;;) {
      // io::result<std::span<const std::byte>>: a piece, borrowed until the next read.
      auto piece = co_await body.read();
      if (!piece && piece.error() == vtr::io::error::connection_reset) {
        // The client stopped sending before the end: what this writes is the answer.
        out.status = 400;
        (void)co_await out.write("the text was cut off\n");
        co_return;
      }
      if (!piece)
        co_return; // too large, too slow or not HTTP: the server answers 413, 408 or 400
      if (piece->empty())
        break; // the end of the text
      bytes += piece->size();
      for (std::byte b : *piece) {
        const char c = static_cast<char>(b);
        lines += c == '\n';
        const bool space = c == ' ' || c == '\n' || c == '\t' || c == '\r';
        words += !space && !in_word;
        in_word = !space;
      }
    }
    char answer[96];
    const int n = std::snprintf(answer, sizeof answer, "%llu lines, %llu words, %llu bytes\n",
                                static_cast<unsigned long long>(lines),
                                static_cast<unsigned long long>(words),
                                static_cast<unsigned long long>(bytes));
    (void)co_await out.write(std::string_view(answer, static_cast<std::size_t>(n)));
  }
};
