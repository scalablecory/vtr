// web's default error page in a Windows program, through http's boundary over simulated
// streams: the exception, each cause inward and what they are named, each with a trace.
// Everything else of the page is web_error_test's.
#include <cstring>
#include <exception>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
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
      if (vtr::exec::turn(ex, world))
        continue;
      const instant next = std::min(ex.next_timer(), world.next_event());
      if (next == instant::max())
        break;
      world.wait(next);
    }
    return reply;
  }
};

// Takes every trace that has a frame out of `page`, and returns how many there were.
int take_traces(std::string& page) {
  constexpr std::string_view heading = "calls, the latest first:\n  #0 0x";
  int taken = 0;
  for (std::size_t at = page.find(heading); at != std::string::npos; at = page.find(heading)) {
    std::size_t end = page.find('\n', at) + 1;
    while (page.compare(end, 2, "  ") == 0)
      end = page.find('\n', end) + 1;
    page.erase(at, end - at);
    ++taken;
  }
  return taken;
}
} // namespace

TEST_CASE("error page on Windows: a nest shows every cause inward, by the application's names") {
  server s;
  const std::string reply = s.get("/nested");
  CHECK(reply.starts_with("HTTP/1.1 500 Internal Server Error\r\n"));
  std::string page = reply.substr(reply.find("\r\n\r\n") + 4);
  CHECK_EQ(take_traces(page), 3);
  // Without symbols of its own, the page names a type as Microsoft's type_info does.
  const std::string outer = "exception: " + std::string(typeid(request_failed).name()) +
                            "\nwhat: request failed\n\n\nthrown while handling this:\n";
  const std::string middle = "exception: " + std::string(typeid(load_failed).name()) +
                             "\nwhat: load <failed>\n\n\n"
                             "thrown while handling this, the root cause:\n";
  const std::string_view inner = "exception: vtr::io_failure\nwhat: I/O failure\n"
                                 "code: I/O failure\n";
  const std::size_t first = page.find(outer), second = page.find(middle), third = page.find(inner);
  REQUIRE(first != std::string::npos);
  REQUIRE(second != std::string::npos);
  REQUIRE(third != std::string::npos);
  CHECK(first < second);
  CHECK(second < third);
  CHECK(!page.contains("the latest first"));
  CHECK(!page.contains("handling a type"));
}

TEST_CASE("error page on Windows: a cause that is no std::exception is said to be one") {
  server s;
  const std::string reply = s.get("/number");
  CHECK(reply.contains("what: load <failed>\n"));
  CHECK(reply.contains("thrown while handling a type not derived from std::exception\n"));
}
