// A JSON result longer than the response buffer served whole by both servers (decision 0124
// item 1): one route table returning a 100 KiB array, over HTTP/1.1 (http's connection) and
// HTTP/2 (http2's), on simulated streams with a virtual clock; the response buffers are 4
// KiB, so the array goes out from many of them.
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http2/client.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;
namespace json = vtr::json;
namespace http = vtr::http;
namespace http2 = vtr::http2;
using namespace vtr::time;

namespace {

using stream_t = vtr::sim::legacy::stream;
using client_t = http2::client<stream_t, vtr::exec::executor>;

struct item {
  std::uint32_t id = 0;
  json::bounded<char, 16> name;
  static constexpr auto json = json::fields("id", &item::id, "name", &item::name);
};

// The array: many_items items of 36 to 39 bytes each, over 100 KiB in all.
constexpr std::size_t many_items = 3000;
struct store {
  std::vector<item> items = [] {
    std::vector<item> v(many_items);
    for (std::size_t i = 0; i < v.size(); ++i) {
      v[i].id = static_cast<std::uint32_t>(i);
      (void)v[i].name.assign("abcdefghijklmnop");
    }
    return v;
  }();
};
std::span<const item> many(store& db) { return db.items; }

struct api : web::routes<web::get<"/many", many>> {};
using router_t = web::router<api, store>;

// The array's text, as json::write gives it.
std::string expected_array() {
  std::string out = "[";
  for (std::size_t i = 0; i < many_items; ++i)
    out += (i ? ",{\"id\":" : "{\"id\":") + std::to_string(i) + ",\"name\":\"abcdefghijklmnop\"}";
  return out + "]";
}

// One simulated world with an executor, both servers' pools (growing response buffers of
// 4 KiB, as a host's) and the request arenas' memory.
struct fixture {
  fixture()
      : backend(world), clock(world), ex(clock_ref(clock)),
        arenas(std::make_unique<vtr::alloc::testing::test_memory>()), router(db) {}
  ~fixture() {
    stop.request_cancel();
    run_until([this] { return ex.stats().live_tasks == 0; }, seconds(60));
  }
  bool run(vtr::task<void> t, duration limit = seconds(600)) {
    struct hook_t : vtr::detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](vtr::detached_hook* hk) noexcept { static_cast<hook_t*>(hk)->done = true; };
    vtr::start_detached(std::move(t), &hook);
    return run_until([&] { return hook.done; }, limit);
  }
  template <class Done>
  bool run_until(Done&& done, duration limit) {
    const instant end = world.now() + limit;
    while (!done()) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= world.poll();
      if (progress)
        continue;
      const instant next = std::min(ex.next_timer(), world.next_event());
      if (next == instant::max() || next > end)
        return false;
      world.wait(next);
    }
    return true;
  }

  vtr::sim::world world;
  vtr::sim::io_backend backend;
  vtr::sim::virtual_clock clock;
  vtr::exec::executor ex;
  vtr::fixed_buffer_pool<32768, 4> conn_pool;
  vtr::paged_buffer_pool<> resp_pool{4096};
  vtr::fixed_buffer_pool<32768, 4> client_pool;
  std::unique_ptr<vtr::alloc::testing::test_memory> arenas;
  http::server_config cfg;
  http::server_stats stats;
  http2::server_config cfg2;
  http2::server_stats stats2;
  http2::client_config ccfg;
  http2::client_stats cstats;
  vtr::io::cancel_source stop;
  store db;
  router_t router;
};

// Sends a GET of `path` over HTTP/1.1, half-closes, and collects the reply until EOF.
vtr::task<void> get_h1(fixture& f, std::string_view path, std::string* reply) {
  auto [client, server] = vtr::sim::legacy::make_stream_pair(f.backend);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.router,
                                    f.cfg, f.stats, f.stop.token(), vtr::default_frames,
                                    f.arenas->memory()));
  const std::string text = "GET " + std::string(path) + " HTTP/1.1\r\nHost: a\r\n\r\n";
  vtr::lease buffer = f.client_pool.try_acquire();
  std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await vtr::io::write_all(client, std::move(buffer));
  (void)client.shutdown_write();
  vtr::io::cancel_source bound;
  vtr::exec::executor::deadline dl(f.ex, bound, f.ex.now() + seconds(120));
  for (;;) {
    auto c = co_await client.read(f.client_pool.try_acquire(), bound.token());
    if (!c.status || *c.status == 0)
      co_return;
    reply->append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  }
}

vtr::task<void> get_h2(client_t& c, std::string_view path, http2::client_response& out, bool* ok) {
  const http2::client_request rq[] = {{.authority = "a", .path = path}};
  http2::client_response rs[] = {out};
  *ok = co_await c.exchange(rq, rs);
  out = rs[0];
}
vtr::task<void> close(client_t& c) { co_await c.close(); }

} // namespace

TEST_CASE("web json serve: a 100 KiB JSON result arrives whole over HTTP/1.1") {
  fixture f;
  std::string reply;
  REQUIRE(f.run(get_h1(f, "/many", &reply)));
  REQUIRE(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  const std::size_t head_end = reply.find("\r\n\r\n");
  REQUIRE(head_end != std::string::npos);
  const std::string body = reply.substr(head_end + 4);
  const std::string expected = expected_array();
  CHECK(body.size() > 100u * 1024);
  CHECK(body == expected);
  CHECK(reply.find("Content-Type: application/json\r\n") != std::string::npos);
  CHECK(reply.find("Content-Length: " + std::to_string(expected.size()) + "\r\n") !=
        std::string::npos);
}

TEST_CASE("web json serve: a 100 KiB JSON result arrives whole over HTTP/2") {
  fixture f;
  auto [client, server] = vtr::sim::legacy::make_stream_pair(f.backend);
  f.ex.spawn(http2::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.router,
                                     f.cfg2, f.stats2, f.stop.token(), f.arenas->memory()));
  client_t c(client, f.ex, f.client_pool, f.ccfg, f.cstats);
  std::vector<std::byte> body(200000);
  std::vector<std::byte> room(vtr::alloc::arena::header_bytes + 2048);
  vtr::alloc::arena arena(room);
  http2::client_response rs{};
  rs.body_storage = body;
  rs.arena = &arena;
  bool ok = false;
  REQUIRE(f.run(get_h2(c, "/many", rs, &ok)));
  CHECK(ok);
  CHECK_EQ(rs.status, 200);
  const std::string got(reinterpret_cast<const char*>(body.data()), rs.body_size);
  CHECK(got == expected_array());
  REQUIRE(f.run(close(c)));
}
