// http's suite of rooms (vtr/http/testing/rooms.hpp) over HTTP/2 and any pair of connected
// streams: a connection for each question, served by http2's server and asked by its client. For
// http2_rooms_test.cpp (simulated and native streams) and http2_rooms_linux_test.cpp (io_uring).
//
// `Net` is where the streams come from:
//   timers()             an io::timer_service that outlives the tasks below
//   spawn(task<void>)    runs a task beside the suite
//   connect()            a task<std::pair<client's stream, server's stream>>
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/http/testing/rooms.hpp>
#include <vtr/http2/client.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace http2_rooms {

using namespace vtr;

template <class Net>
class over {
public:
  using timers_type = std::remove_reference_t<decltype(std::declval<Net&>().timers())>;
  using site_type = http::testing::rooms_site<timers_type>;

  explicit over(Net& net) : site(net.timers()), net_(&net) {
    server_cfg.write_timeout = time::seconds(5);
  }

  task<http::testing::rooms_answer> ask(std::string_view method, std::string_view path) {
    auto [near, far] = co_await net_->connect();
    net_->spawn(serve(std::move(far)));
    http2::client_config cfg;
    cfg.read_timeout = time::seconds(10);
    http2::client_stats stats;
    http2::client client(near, net_->timers(), client_buffers_, cfg, stats);
    const http2::client_request request{.method = method, .authority = "h", .path = path};
    std::vector<std::byte> body(250'000), room(alloc::arena::header_bytes + 4096);
    alloc::arena arena(room);
    http2::client_response response;
    response.body_storage = body;
    response.arena = &arena;
    (void)co_await client.exchange({&request, 1}, {&response, 1});
    http::testing::rooms_answer out;
    out.status = response.status;
    out.body.assign(reinterpret_cast<const char*>(body.data()), response.body_size);
    out.whole = response.result == http2::outcome::complete && !response.truncated;
    for (const http::field& each : response.fields)
      if (each.name == "content-length")
        out.length = each.value;
    co_await client.close();
    co_return out;
  }

  task<void> leave(std::string_view path) {
    auto [near, far] = co_await net_->connect();
    net_->spawn(serve(std::move(far)));
    http2::config cfg;
    cfg.side = http2::role::client;
    http2::stats stats;
    http2::connection_storage<> storage;
    http2::connection client(cfg, storage.view(), stats);
    lease out = client_buffers_.try_acquire();
    const http::field pseudo[] = {
        {":method", "GET"}, {":scheme", "http"}, {":path", path}, {":authority", "h"}};
    out.commit(static_cast<std::uint32_t>(client.write_control(out.spare())));
    std::uint32_t id = 0;
    const auto head = client.write_request({pseudo, {}, {}}, true, out.spare(), id);
    VTR_ASSERT(head.has_value());
    out.commit(static_cast<std::uint32_t>(*head));
    (void)co_await io::write_all(near, std::move(out));
    co_await io::pause_until(net_->timers(), net_->timers().now() + time::milliseconds(50), {});
    near.close();
  }

  task<bool> settled(std::uint32_t held) {
    for (int i = 0; i < 10'000; ++i) {
      if (site.running == 0 && serving_ == 0 && answers.in_use() == held)
        co_return true;
      co_await io::pause_until(net_->timers(), net_->timers().now() + time::milliseconds(1), {});
    }
    std::fprintf(stderr, "  not settled: %d handlers, %d connections, %u buffers\n", site.running,
                 serving_, answers.in_use());
    co_return false;
  }

  // Runs the suite; the report is the caller's to check.
  task<void> run(io::testing::report* results) {
    co_await http::testing::run_rooms_suite(*this, site, *results);
  }

  fixed_buffer_pool<4096, 32> answers;
  http2::server_config server_cfg;
  http2::server_stats server_stats;
  site_type site;

private:
  template <class Stream>
  task<void> serve(Stream stream) {
    ++serving_;
    co_await http2::serve_connection(std::move(stream), net_->timers(), connections_, answers, site,
                                     server_cfg, server_stats, stop_.token());
    --serving_;
  }

  Net* net_;
  fixed_buffer_pool<32768, 12> connections_;
  fixed_buffer_pool<32768, 4> client_buffers_;
  io::cancel_source stop_;
  int serving_ = 0;
};

// Prints what failed; true when nothing did.
inline bool passed(const io::testing::report& results) {
  if (!results.ok())
    std::fprintf(stderr, "  case '%s' failed: %s (line %d) %s\n",
                 results.suite_case != nullptr ? results.suite_case : "?", results.expr,
                 results.line, results.what);
  return results.ok();
}

} // namespace http2_rooms
