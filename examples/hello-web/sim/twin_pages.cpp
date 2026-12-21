// hello-web's twin under a refusing page source (decision 0113 item 11): the application
// host's pools (its frames, its receive buffers and its connections' buffers) take their
// slabs from the host's sim::faulty_allocator (sim_network.hpp's basic_sim_host::pages),
// and the request arenas their pages from one the case installs. A refused page is
// back-pressure, not a failure: a SYN dropped (or answered with a SYN cookie), a receive
// buffer not posted, a request answered 503; and once pages return, new connections are
// served and the host holds what a twin that was never refused holds. Each case bounds the
// work done while refused, so a spin fails instead of hanging. Host 2 serves the
// application, 4 is the client.
#include <cstring>
#include <string>
#include <vtr/allocators/pool.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/app.hpp>

#include "ipv6_link.hpp"

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {

// What the client saw: the status code (0: no response) and the body.
struct reply {
  int code = 0;
  std::string body;
  bool done = false; // the exchange ended (answered or not)
};

// GET `path` with Connection: close, the response read to its end.
task<void> get(net::stack& client, buffer_pool& pool, std::string path, reply* out) {
  net::legacy::tcp_stream_source streams(net::tcp_stream_source{&client});
  auto s = co_await streams.connect({addr(2), 80}, {});
  if (!s)
    co_return;
  const std::string request = "GET " + path + " HTTP/1.1\r\nHost: vtr\r\nConnection: close\r\n\r\n";
  vtr::lease req = pool.try_acquire();
  std::memcpy(req.append(static_cast<std::uint32_t>(request.size())).data(), request.data(),
              request.size());
  if (!(co_await io::write_all(*s, std::move(req), {}, io::write_option::flush)).status)
    co_return;
  std::string text;
  vtr::lease in = pool.try_acquire();
  for (;;) {
    auto c = co_await s->read(std::move(in), {});
    in = std::move(c.buffer);
    if (!c.status || *c.status == 0)
      break;
    text.append(reinterpret_cast<const char*>(in.bytes().data()), in.size());
    in.clear();
  }
  if (text.size() < 12 || !text.starts_with("HTTP/1.1 "))
    co_return;
  out->code = std::stoi(text.substr(9, 3));
  const auto blank = text.find("\r\n\r\n");
  out->body = blank == std::string::npos ? std::string{} : text.substr(blank + 4);
}

// The request arenas' heap through a faulty allocator: arena_memory's take and give.
using faulty_heap = sim::faulty_allocator<alloc::default_pool>;
void* heap_take(void* ctx, std::size_t bytes, std::size_t align) noexcept {
  return static_cast<faulty_heap*>(ctx)->allocate(bytes, align);
}
void heap_give(void* ctx, void* block, std::size_t bytes, std::size_t align) noexcept {
  static_cast<faulty_heap*>(ctx)->deallocate(block, bytes, align);
}

struct twin {
  // `syn_cookies`: the application host's stack answers a SYN it cannot hold with a
  // cookie (the stack's default). `page_limit`: the application host's pages from its
  // start (unlimited: as an image with memory to spare).
  explicit twin(bool syn_cookies = true,
                std::size_t page_limit = sim::faulty_allocator<>::unlimited)
      : env(random::key{1, 2}), sim(1) {
    sim.syn_cookies = syn_cookies;
    sim.page_limit = page_limit;
    sim.add_host(2);
    sim.syn_cookies = true;
    sim.page_limit = sim::faulty_allocator<>::unlimited;
    sim.add_host(4);
    env.stack = &sim.hosts[0]->net;
    env.ex = &sim.ex;
    env.stop = stop.token();
    web::sim_host::current = &env;
    started = vtr::platform::app_main();
    web::sim_host::current = nullptr;
    // The arenas' heap goes through `heap` before any request takes a page.
    env.arenas->take = heap_take;
    env.arenas->give = heap_give;
    env.arenas->ctx = &heap;
  }
  ~twin() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  // Starts a GET of `path`; out.done once it ends.
  void start(std::string path) {
    out = {};
    hook.self = this;
    hook.on_done = [](detached_hook* h) noexcept {
      static_cast<done_hook*>(h)->self->out.done = true;
    };
    start_detached(get(sim.hosts[1]->net, client_pool, std::move(path), &out), &hook);
  }
  // A GET of `path` to its end.
  reply request(std::string path) {
    start(std::move(path));
    REQUIRE(sim.run_until([&] { return out.done; }, seconds(120)));
    return out;
  }
  // Runs the network for `span` with nothing asked.
  void idle(duration span) {
    (void)sim.run_until([] { return false; }, span);
  }

  hello_twin::twin_network::host_type& app() { return *sim.hosts[0]; }
  [[nodiscard]] const net::stack_stats& app_stats() { return app().net.stats(); }

  // The pools and the environment (which owns the application's) before the network; the
  // arenas' heap before the environment, whose arena memory gives its spare page back.
  fixed_buffer_pool<4096, 8> client_pool;
  faulty_heap heap{3};
  web::sim_host::environment env;
  hello_twin::twin_network sim;
  io::cancel_source stop;
  int started = -1;
  reply out;
  struct done_hook : detached_hook {
    twin* self = nullptr;
  } hook;
};

// What a twin that was never refused holds once it has served one GET / and gone idle:
// the application host's pages, the arenas' heap runs and the TCP pools' slabs.
struct held {
  std::size_t pages = 0, heap_runs = 0, tcp_slabs = 0;
  friend bool operator==(const held&, const held&) = default;
};
held holding(twin& t) {
  return {t.app().pages.pages_held(), t.heap.runs_held(),
          t.app().tcp.rx.slabs().slabs + t.app().tcp.tx.slabs().slabs};
}
held baseline(bool syn_cookies) {
  twin t(syn_cookies);
  t.idle(seconds(2));
  CHECK_EQ(t.request("/").code, 200);
  t.idle(seconds(5));
  return holding(t);
}

} // namespace

TEST_CASE("hello-web pages twin: a refused page drops the SYN, and the client is served once "
          "pages return") {
  twin t(false);
  REQUIRE(t.started == 0);
  t.idle(seconds(2)); // the host's start: its frames' and receive buffers' slabs taken
  auto& pages = t.app().pages;
  pages.page_limit = pages.pages_held(); // no pool may grow: the TCP pools are empty
  const std::uint64_t timers = t.sim.ex.stats().timers_fired;
  t.start("/");
  CHECK(!t.sim.run_until([&] { return t.out.done; }, seconds(5)));
  // The client's SYN and its retransmissions went unanswered: no reset, no connection.
  CHECK(t.app_stats().tcp_syn_dropped >= 2u);
  CHECK_EQ(t.app_stats().tcp_resets_sent, 0u);
  CHECK_EQ(t.app().net.connections_in_use(), 0u);
  CHECK(pages.refusals() >= 2u);
  CHECK(t.app().tcp.rx.slabs().refusals >= 2u);
  CHECK_EQ(t.app().tcp.rx.stats().live_bytes, 0u); // the slot gave back what it had
  // Waiting, not spinning: the timers of 5 s of an idle host and a client's SYN backoff.
  CHECK(t.sim.ex.stats().timers_fired - timers < 100u);
  pages.recover();
  const instant back = t.sim.ex.now();
  REQUIRE(t.sim.run_until([&] { return t.out.done; }, seconds(30)));
  CHECK_EQ(t.out.code, 200);
  CHECK_EQ(t.out.body, "Hello from vtr!\n");
  CHECK(t.sim.ex.now() - back < seconds(10)); // at the client's next SYN
  t.idle(seconds(5));
  CHECK(holding(t) == baseline(false));
}

TEST_CASE("hello-web pages twin: with SYN cookies a refused connection is made from its cookie "
          "once pages return") {
  twin t;
  REQUIRE(t.started == 0);
  t.idle(seconds(2));
  auto& pages = t.app().pages;
  pages.page_limit = pages.pages_held();
  const std::uint64_t timers = t.sim.ex.stats().timers_fired;
  t.start("/");
  CHECK(!t.sim.run_until([&] { return t.out.done; }, seconds(5)));
  // Answered without state; the returning ACK and the request find no buffer either, each
  // dropped and counted (no reset: the client's retransmission tries again).
  CHECK(t.app_stats().tcp_syn_cookies_sent >= 1u);
  CHECK_EQ(t.app_stats().tcp_syn_cookies_accepted, 0u);
  CHECK(t.app_stats().tcp_syn_dropped >= 1u);
  CHECK_EQ(t.app_stats().tcp_resets_sent, 0u);
  CHECK_EQ(t.app().net.connections_in_use(), 0u);
  CHECK(pages.refusals() >= 2u);
  CHECK(t.sim.ex.stats().timers_fired - timers < 100u);
  pages.recover();
  REQUIRE(t.sim.run_until([&] { return t.out.done; }, seconds(60)));
  CHECK_EQ(t.out.code, 200);
  CHECK_EQ(t.out.body, "Hello from vtr!\n");
  CHECK(t.app_stats().tcp_syn_cookies_accepted >= 1u);
  t.idle(seconds(5));
  CHECK(holding(t) == baseline(true));
}

TEST_CASE("hello-web pages twin: a host with no page posts no receive buffer, backs off, and "
          "serves once pages return") {
  twin t(true, 0);
  REQUIRE(t.started == 0);
  t.start("/");
  CHECK(!t.sim.run_until([&] { return t.out.done; }, seconds(5)));
  CHECK_EQ(t.app_stats().rx_frames, 0u);
  const std::size_t tries = t.app().rx.stats().acquire_failures;
  CHECK(tries >= 2u);
  // The receive loop's backoff doubles to 64 ms (device.hpp): about 80 tries in 5 s.
  CHECK(tries <= 5000 / 64 + 8);
  CHECK(t.app().rx.slabs().refusals == tries);
  t.app().pages.recover();
  REQUIRE(t.sim.run_until([&] { return t.out.done; }, seconds(60)));
  CHECK_EQ(t.out.code, 200);
  CHECK(t.app_stats().rx_frames > 0u);
  t.idle(seconds(5));
  CHECK(holding(t) == baseline(true));
}

TEST_CASE("hello-web pages twin: a refused request arena is answered 503, and the next request "
          "is served") {
  twin t;
  REQUIRE(t.started == 0);
  t.idle(seconds(2));
  t.heap.fail_after = 0;
  const reply refused = t.request("/");
  CHECK_EQ(refused.code, 503);
  CHECK_EQ(t.env.server->arena_refusals, 1u);
  CHECK_EQ(t.env.arenas->stats.refusals, 1u);
  CHECK_EQ(t.heap.runs_held(), 0u);
  t.heap.recover();
  const reply served = t.request("/");
  CHECK_EQ(served.code, 200);
  CHECK_EQ(served.body, "Hello from vtr!\n");
  CHECK_EQ(t.env.server->arena_refusals, 1u);
  t.idle(seconds(5));
  CHECK(holding(t) == baseline(true));
}
