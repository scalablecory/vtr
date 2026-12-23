// web's default error page in a Windows program, through http's boundary over simulated
// streams: the exception, each cause inward and what they are named, with no trace, since
// throw-trace captures none there. Everything else of the page is web_error_test's, which
// needs traces.
#include <cstring>
#include <exception>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;
namespace http = vtr::http;
using namespace vtr::time;

namespace {
struct load_failed : std::exception {
  const char* what() const noexcept override { return "load <failed>"; }
};
struct request_failed : std::exception {
  const char* what() const noexcept override { return "request failed"; }
};
void raise() { vtr::raise<vtr::io_failure>(vtr::errc::io_failure); }
void (*volatile raise_fn)() = raise;
void load() {
  try {
    raise_fn();
  } catch (const vtr::io_failure&) {
    std::throw_with_nested(load_failed{});
  }
}
void (*volatile load_fn)() = load;

std::string_view nested_route() {
  try {
    load_fn();
  } catch (const load_failed&) {
    std::throw_with_nested(request_failed{});
  }
  return {};
}
std::string_view number_route() {
  try {
    throw 7;
  } catch (int) {
    std::throw_with_nested(load_failed{});
  }
  return {};
}
struct api : web::routes<web::get<"/nested", nested_route>, web::get<"/number", number_route>> {};
struct state {};

// What a connection answers to a GET of `target`, as plain text.
struct server {
  vtr::sim::world world;
  vtr::sim::io_backend backend{world};
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor ex{clock_ref(clock)};
  vtr::fixed_buffer_pool<16384, 2> connections;
  vtr::fixed_buffer_pool<4096, 4> responses;
  vtr::fixed_buffer_pool<4096, 8> client_buffers;
  http::server_config cfg;
  http::server_stats stats;
  state app;
  web::basic_error_page<> errors;
  web::router<api, state, web::basic_error_page<>> router{app, errors};

  static vtr::task<void> exchange(server& s, std::string text, std::string* reply) {
    auto [client, peer] = vtr::sim::legacy::make_stream_pair(s.backend);
    s.ex.spawn(http::serve_connection(std::move(peer), s.ex, s.connections, s.responses, s.router,
                                      s.cfg, s.stats, vtr::io::cancel_token{}));
    vtr::lease buffer = s.client_buffers.try_acquire();
    std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
                text.size());
    (void)co_await vtr::io::write_all(client, std::move(buffer));
    (void)client.shutdown_write();
    for (;;) {
      auto c = co_await client.read(s.client_buffers.try_acquire());
      if (!c.status || *c.status == 0)
        co_return;
      reply->append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
    }
  }
  std::string get(std::string_view target) {
    std::string reply;
    ex.spawn(exchange(
        *this, "GET " + std::string(target) + " HTTP/1.1\r\nHost: a\r\nAccept: text/plain\r\n\r\n",
        &reply));
    const instant end = world.now() + seconds(60);
    while (ex.stats().live_tasks != 0 && world.now() < end) {
      if (ex.fire_timers() + ex.run_ready(64) > 0 || world.poll())
        continue;
      const instant next = std::min(ex.next_timer(), world.next_event());
      if (next == instant::max())
        break;
      world.wait(next);
    }
    return reply;
  }
};
} // namespace

TEST_CASE("error page on Windows: a nest shows every cause inward, by the application's names") {
  server s;
  const std::string reply = s.get("/nested");
  CHECK(reply.starts_with("HTTP/1.1 500 Internal Server Error\r\n"));
  const auto page = reply.substr(reply.find("\r\n\r\n") + 4);
  // Without symbols of its own, the page names a type as Microsoft's type_info does.
  const std::string outer = "exception: " + std::string(typeid(request_failed).name()) +
                            "\nwhat: request failed\ntrace: none";
  const std::string middle = "caused by: " + std::string(typeid(load_failed).name()) +
                             "\nwhat: load <failed>\ntrace: none";
  const std::string_view inner = "caused by: vtr::io_failure\ncode: I/O failure\n"
                                 "what: I/O failure\ntrace: none";
  const std::size_t first = page.find(outer), second = page.find(middle), third = page.find(inner);
  REQUIRE(first != std::string::npos);
  REQUIRE(second != std::string::npos);
  REQUIRE(third != std::string::npos);
  CHECK(first < second);
  CHECK(second < third);
  CHECK(!page.contains("(the throw first)"));
  CHECK(!page.contains("caused by: a type"));
}

TEST_CASE("error page on Windows: a cause that is no std::exception is said to be one") {
  server s;
  const std::string reply = s.get("/number");
  CHECK(reply.contains("what: load <failed>\n"));
  CHECK(reply.contains("caused by: a type not derived from std::exception\n"));
}
