// The HTTP server waiting for its buffers (vtr/http/sources.hpp) over two real transports:
// the native stack on two simulated hosts, and io_uring kernel sockets whose receive ring
// has a source too. Each scenario runs with fixed pools emptied by held leases and with
// paged pools whose allocator refuses, for the request's buffer and for the response's. The
// policy itself (deadlines, failures, each kind of handler) is tested over simulated
// streams in http_sources_test.cpp and http_sources_stream_test.cpp.
#include <vtr/net/testing/sim_network.hpp>

#include "../examples/source_exchange_listener.hpp"
#include <memory>
#include <string>
#include <vector>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/source_stream.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/notifying_buffer_pool.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/legacy.hpp>

using namespace vtr;
using time::milliseconds;

namespace {
namespace examples = http::examples;
using notifier = examples::publish_release;

// A pool with a source that a test empties and refills.
template <std::uint32_t Size>
struct fixed_supply {
  using pool_type = notifying_fixed_buffer_pool<Size, 2, notifier>;
  explicit fixed_supply(exec::executor& ex) : waits(ex) {}
  examples::waitable_pool<pool_type> waits;
  std::vector<lease> held;
  void exhaust() {
    while (waits.pool().available() != 0)
      held.push_back(waits.pool().try_acquire());
  }
  void recover() { held.clear(); }
  [[nodiscard]] std::size_t failed_tries() { return waits.pool().stats().acquire_failures; }
};
// The same over an allocator that refuses, with no lease alive to say it recovered.
template <std::uint32_t Size>
struct paged_supply {
  using memory_ref = alloc::allocator_ref<sim::faulty_allocator<>>;
  using pool_type = notifying_paged_buffer_pool<notifier, memory_ref>;
  explicit paged_supply(exec::executor& ex)
      : waits(ex, [this](notifier notify) { return pool_type(Size, notify, memory_ref(memory)); }) {
  }
  sim::faulty_allocator<> memory{23};
  examples::waitable_pool<pool_type> waits;
  void exhaust() { memory.fail_after = 0; }
  void recover() {
    memory.recover();
    waits.pool().notify_recovery();
  }
  [[nodiscard]] std::size_t failed_tries() const { return memory.refusals(); }
};

// The server's two pools, one of which a scenario starves.
template <template <std::uint32_t> class Supply>
struct supplies {
  explicit supplies(exec::executor& ex) : requests(ex), responses(ex) {}
  Supply<16384> requests;
  Supply<4096> responses;
  bool starve_response = false;
  void exhaust() { starve_response ? responses.exhaust() : requests.exhaust(); }
  void recover() { starve_response ? responses.recover() : requests.recover(); }
  [[nodiscard]] std::size_t failed_tries() {
    return starve_response ? responses.failed_tries() : requests.failed_tries();
  }
  [[nodiscard]] bool all_back() {
    return requests.waits.pool().stats().live_bytes == 0 &&
           responses.waits.pool().stats().live_bytes == 0;
  }
};

// /keep detaches the request; /flood streams 4 MiB, which a client that reads nothing
// stops; anything else answers "ok".
struct handler_type {
  exec::executor* ex;
  std::vector<std::byte> flood = std::vector<std::byte>(4 << 20);
  http::retention_budget budget{1 << 20};
  http::retained kept{};
  bool flood_sent = true;
  time::instant flood_ended{};
  bool streams(const http::request_head& head) const noexcept { return head.target == "/flood"; }
  task<void> operator()(const http::request& rq, http::response& rs) {
    if (rq.path() == "/keep")
      kept = rq.detach(budget);
    (void)rs.write("ok");
    co_return;
  }
  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body&, Out& out) {
    flood_sent = static_cast<bool>(co_await out.write_borrowed(flood));
    flood_ended = ex->now();
  }
};

struct transcript {
  std::string bytes;
  bool ended = false;
};
constexpr std::string_view plain =
    "GET /plain HTTP/1.1\r\nHost: example\r\nConnection: close\r\n\r\n";
constexpr std::string_view keep = "POST /keep HTTP/1.1\r\nHost: example\r\nConnection: close\r\n"
                                  "Content-Length: 4\r\n\r\nbody";
constexpr std::string_view flood = "GET /flood HTTP/1.1\r\nHost: example\r\n\r\n";
constexpr std::string_view ok = "HTTP/1.1 200 OK\r\n";

// What a scenario works with, whichever transport it runs on.
template <class Supplies>
struct setting {
  exec::executor* ex;
  Supplies* store;
  handler_type* handler;
  http::server_config* config;
  io::cancel_source* server_stop;
  buffer_pool* clients;
};

// Connects, sends `request` and reads to the end, or closes unread after `leave_after`.
template <class Connect>
task<void> client(Connect connect, exec::executor* ex, buffer_pool* pool, std::string_view request,
                  transcript* out, time::duration leave_after = {}) {
  auto opened = co_await connect();
  if (opened) {
    lease sent = pool->try_acquire();
    std::memcpy(sent.append(static_cast<std::uint32_t>(request.size())).data(), request.data(),
                request.size());
    (void)co_await io::write_all(*opened, std::move(sent));
    while (leave_after.ns == 0) {
      auto got = co_await opened->read(pool->try_acquire());
      if (!got.status || *got.status == 0)
        break;
      out->bytes.append(reinterpret_cast<const char*>(got.buffer.bytes().data()),
                        got.buffer.size());
    }
    if (leave_after.ns != 0)
      co_await ex->sleep_for(leave_after);
    opened->close();
  }
  out->ended = true;
}

template <class Done>
task<void> until(exec::executor* ex, Done done) {
  for (int step = 0; step < 5000 && !done(); ++step)
    co_await ex->sleep_for(milliseconds(1));
  CHECK(done());
}

// One request on a pool that is no longer starved, and its storage back.
template <class Setting, class Connect>
task<void> served(Setting with, Connect connect, std::string_view request) {
  transcript last;
  with.ex->spawn(client(connect, with.ex, with.clients, request, &last));
  co_await until(with.ex, [&] { return last.ended; });
  CHECK(last.bytes.starts_with(ok));
  CHECK(last.bytes.ends_with("ok"));
}

// Two connections wait without trying again, one leaves, and the other is served.
struct recovery {
  template <class Setting, class Connect>
  static task<void> run(Setting with, Connect connect) {
    with.store->exhaust();
    transcript stays, leaves;
    with.ex->spawn(client(connect, with.ex, with.clients, plain, &stays));
    with.ex->spawn(client(connect, with.ex, with.clients, plain, &leaves, milliseconds(60)));
    co_await with.ex->sleep_for(milliseconds(40));
    const auto tries = with.store->failed_tries();
    CHECK(tries >= 1);
    co_await with.ex->sleep_for(milliseconds(60));
    CHECK_EQ(with.store->failed_tries(), tries);
    CHECK(leaves.ended);
    CHECK(!stays.ended);
    with.store->recover();
    co_await until(with.ex, [&] { return stays.ended; });
    CHECK(stays.bytes.starts_with(ok));
    co_await served(with, connect, plain);
    // A detached body outlives its connection and still counts against the pool.
    co_await served(with, connect, keep);
    co_await until(with.ex,
                   [&] { return with.store->responses.waits.pool().stats().live_bytes == 0; });
    const auto body = with.handler->kept.bytes();
    CHECK_EQ(std::string_view(reinterpret_cast<const char*>(body.data()), body.size()), "body");
    CHECK(!with.store->all_back());
    with.handler->kept.release();
    co_await until(with.ex, [&] { return with.store->all_back(); });
  }
};

// The wait ends at its deadline with nothing sent, and the server serves on.
struct expiry {
  template <class Setting, class Connect>
  static task<void> run(Setting with, Connect connect) {
    with.config->idle_timeout = with.config->write_timeout = milliseconds(100);
    with.store->exhaust();
    const time::instant start = with.ex->now();
    transcript late;
    with.ex->spawn(client(connect, with.ex, with.clients, plain, &late));
    co_await until(with.ex, [&] { return late.ended; });
    CHECK(late.bytes.empty());
    CHECK(with.ex->now() - start >= milliseconds(100));
    with.store->recover();
    co_await served(with, connect, plain);
    co_await until(with.ex, [&] { return with.store->all_back(); });
  }
};

// The server's stop ends the wait.
struct server_stop {
  template <class Setting, class Connect>
  static task<void> run(Setting with, Connect connect) {
    with.store->exhaust();
    transcript cut;
    with.ex->spawn(client(connect, with.ex, with.clients, plain, &cut));
    co_await with.ex->sleep_for(milliseconds(50));
    CHECK(!cut.ended);
    with.server_stop->request_cancel();
    co_await until(with.ex, [&] { return cut.ended; });
    CHECK(cut.bytes.empty());
    with.store->recover();
    co_await until(with.ex, [&] { return with.store->all_back(); });
  }
};

// A write that waited 100 ms for its buffer has the rest of its 300 ms to send, and the
// transport gives back what it had accepted.
struct stalled_send {
  template <class Setting, class Connect>
  static task<void> run(Setting with, Connect connect) {
    with.config->write_timeout = milliseconds(300);
    with.store->exhaust();
    const time::instant start = with.ex->now();
    transcript never_reads;
    with.ex->spawn(client(connect, with.ex, with.clients, flood, &never_reads, milliseconds(1000)));
    co_await with.ex->sleep_for(milliseconds(100));
    with.store->recover();
    co_await until(with.ex, [&] { return never_reads.ended; });
    CHECK(!with.handler->flood_sent);
    const time::duration took = with.handler->flood_ended - start;
    CHECK(took >= milliseconds(300));
    CHECK(took < milliseconds(390)); // not 300 from the buffer's arrival at 100
    co_await until(with.ex, [&] { return with.store->all_back(); });
    co_await served(with, connect, plain);
  }
};

// --- the native stack on the simulator -----------------------------------------------------

using network = net::testing::sim_network;
constexpr std::uint16_t http_port = 80;

template <class Scenario, template <std::uint32_t> class Supply>
void run_native(bool starve_response) {
  fixed_buffer_pool<4096, 8> clients;
  http::server_config config;
  http::server_stats stats;
  io::cancel_source stop;
  network n(11);
  using store_type = supplies<Supply>;
  const auto store = std::make_unique<store_type>(n.ex);
  store->starve_response = starve_response;
  handler_type handler{&n.ex};
  {
    auto& server = n.add_host(1);
    auto& client_host = n.add_host(2);
    auto inner = net::legacy::tcp_listen(server.net, http_port);
    REQUIRE(inner.has_value());
    http::source_listener listener(std::move(*inner), store->requests.waits.source(),
                                   store->responses.waits.source());
    n.ex.spawn(http::serve_sources(listener, n.ex, n.ex, handler, config, stats, 4, stop.token()));
    setting<store_type> with{&n.ex, store.get(), &handler, &config, &stop, &clients};
    auto connect = [&client_host] {
      return net::legacy::tcp_connect(client_host.net, {net::testing::addr(1), http_port});
    };
    CHECK(n.run(Scenario::run(with, connect), time::seconds(120)));
    stop.request_cancel();
    CHECK(n.run_until([&] { return n.ex.stats().live_tasks == 0; }, time::seconds(60)));
  }
  CHECK(store->all_back());
}

// --- io_uring on loopback -------------------------------------------------------------------

template <class Scenario, template <std::uint32_t> class Supply>
void run_uring(bool starve_response) {
  fixed_buffer_pool<4096, 8> clients;
  http::server_config config;
  http::server_stats stats;
  io::cancel_source stop;
  uring::sized_ring<> ring;
  REQUIRE(ring.init().has_value());
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  using store_type = supplies<Supply>;
  const auto store = std::make_unique<store_type>(ex);
  store->starve_response = starve_response;
  handler_type handler{&ex};
  fixed_supply<2048> receives(ex);
  {
    uring::selected_buffer_ring buffers(ring, receives.waits.source(), {.entries = 2});
    auto listener = examples::listen_with_sources(
        ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0}, buffers,
        store->requests.waits.source(), store->responses.waits.source());
    ex.spawn(http::serve_sources(listener, ex, ex, handler, config, stats, 4, stop.token()));
    setting<store_type> with{&ex, store.get(), &handler, &config, &stop, &clients};
    auto connect = [&ring, &listener] {
      return uring::legacy::connect(ring, listener.local_endpoint());
    };
    exec::run(ex, Scenario::run(with, connect), buffers);
    stop.request_cancel();
    exec::drain(ex, buffers);
  }
  CHECK(store->all_back());
  CHECK_EQ(receives.waits.pool().stats().live_bytes, 0u);
}

template <class Scenario>
void run_native_all() {
  for (const bool starve_response : {false, true}) {
    run_native<Scenario, fixed_supply>(starve_response);
    run_native<Scenario, paged_supply>(starve_response);
  }
}
template <class Scenario>
void run_uring_all() {
  for (const bool starve_response : {false, true}) {
    run_uring<Scenario, fixed_supply>(starve_response);
    run_uring<Scenario, paged_supply>(starve_response);
  }
}
} // namespace

TEST_CASE("http sources, native stack: waiting connections are served once a buffer is back") {
  run_native_all<recovery>();
}
TEST_CASE("http sources, native stack: a wait ends quietly at its deadline") {
  run_native_all<expiry>();
}
TEST_CASE("http sources, native stack: the server's stop ends a wait") {
  run_native_all<server_stop>();
}
TEST_CASE("http sources, native stack: a stalled write's wait counts against its deadline") {
  run_native<stalled_send, fixed_supply>(true);
  run_native<stalled_send, paged_supply>(true);
}

TEST_CASE("http sources, io_uring: waiting connections are served once a buffer is back") {
  run_uring_all<recovery>();
}
TEST_CASE("http sources, io_uring: a wait ends quietly at its deadline") {
  run_uring_all<expiry>();
}
TEST_CASE("http sources, io_uring: the server's stop ends a wait") { run_uring_all<server_stop>(); }
