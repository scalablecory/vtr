// http's suite of rooms (vtr/http/testing/rooms.hpp) over HTTP/1.1 and any pair of connected
// streams: a connection for each question, whose client reads to its end. For
// http_rooms_streams_test.cpp (simulated and native streams) and http_rooms_linux_test.cpp
// (io_uring). The same for HTTP/2 is `libraries/net/http2/tests/rooms_over.hpp`.
//
// `Net` is where the streams come from:
//   timers()             an io::timer_service that outlives the tasks below
//   spawn(task<void>)    runs a task beside the suite
//   connect()            a task<std::pair<client's stream, server's stream>>
#pragma once

#include "answer_bytes.hpp"
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/http/server.hpp>
#include <vtr/http/testing/rooms.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace {

template <class Net>
class rooms_over {
public:
  using timers_type = std::remove_reference_t<decltype(std::declval<Net&>().timers())>;
  using site_type = vtr::http::testing::rooms_site<timers_type>;

  explicit rooms_over(Net& net) : site(net.timers()), net_(&net) {
    server_cfg.write_timeout = vtr::time::seconds(5);
  }

  vtr::task<vtr::http::testing::rooms_answer> ask(std::string_view method, std::string_view path) {
    auto [near, far] = co_await net_->connect();
    net_->spawn(serve(std::move(far)));
    (void)co_await vtr::io::write_all(near, request(method, path));
    answer_bytes came;
    came.head = method == "HEAD";
    while (!came.closed) {
      auto got = co_await near.read(client_buffers_.try_acquire());
      came.broken = !got.status.has_value();
      came.closed = came.broken || *got.status == 0;
      if (!came.closed)
        came.raw.append(reinterpret_cast<const char*>(got.buffer.bytes().data()),
                        got.buffer.size());
    }
    near.close();
    came.look();
    vtr::http::testing::rooms_answer out;
    out.status = static_cast<std::uint16_t>(came.status);
    out.body = came.got;
    out.length = came.length;
    out.whole = came.ended && !came.reset;
    co_return out;
  }

  vtr::task<void> leave(std::string_view path) {
    auto [near, far] = co_await net_->connect();
    net_->spawn(serve(std::move(far)));
    (void)co_await vtr::io::write_all(near, request("GET", path));
    co_await pause(50);
    near.close();
  }

  vtr::task<bool> settled(std::uint32_t held) {
    for (int i = 0; i < 10'000; ++i) {
      if (site.running == 0 && serving_ == 0 && answers.in_use() == held)
        co_return true;
      co_await pause(1);
    }
    std::fprintf(stderr, "  not settled: %d handlers, %d connections, %u buffers\n", site.running,
                 serving_, answers.in_use());
    co_return false;
  }

  // Runs the suite; the report is the caller's to check.
  vtr::task<void> run(vtr::io::testing::report* results) {
    co_await vtr::http::testing::run_rooms_suite(*this, site, *results);
  }

  vtr::fixed_buffer_pool<4096, 32> answers;
  vtr::http::server_config server_cfg;
  vtr::http::server_stats server_stats;
  site_type site;

private:
  vtr::lease request(std::string_view method, std::string_view path) {
    const std::string text = std::string(method) + " " + std::string(path) +
                             " HTTP/1.1\r\nHost: h\r\nConnection: close\r\n\r\n";
    vtr::lease made = client_buffers_.try_acquire();
    std::memcpy(made.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
                text.size());
    return made;
  }
  vtr::task<void> pause(int milliseconds) {
    (void)co_await vtr::io::pause_until(
        net_->timers(), net_->timers().now() + vtr::time::milliseconds(milliseconds), {});
  }
  template <class Stream>
  vtr::task<void> serve(Stream stream) {
    ++serving_;
    co_await vtr::http::serve_connection(std::move(stream), net_->timers(), connections_, answers,
                                         site, server_cfg, server_stats, stop_.token());
    --serving_;
  }

  Net* net_;
  vtr::fixed_buffer_pool<4096, 12> connections_;
  vtr::fixed_buffer_pool<4096, 4> client_buffers_;
  vtr::io::cancel_source stop_;
  int serving_ = 0;
};

// Prints what failed; true when nothing did.
inline bool passed(const vtr::io::testing::report& results) {
  if (!results.ok())
    std::fprintf(stderr, "  case '%s' failed: %s (line %d) %s\n",
                 results.suite_case != nullptr ? results.suite_case : "?", results.expr,
                 results.line, results.what);
  return results.ok();
}

} // namespace
