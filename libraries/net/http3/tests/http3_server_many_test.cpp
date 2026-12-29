// http3::server with a thousand connections over the simulator's datagram network: a request
// costs what it costs with ten, and the server's end leaves nothing behind. The cost is
// counted in instructions, by the processor, so neither the load of the machine nor its speed
// changes the answer; where the system lets nobody count, that case is skipped.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>
#include <vtr/pools/paged_buffer_pool.hpp>
#ifdef __linux__
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include "http3_server_scenario.hpp"

using namespace http3_server_scenario;

namespace {

// Instructions of this thread outside the kernel, or nothing where they cannot be counted.
class instruction_counter {
public:
  instruction_counter() noexcept {
#ifdef __linux__
    perf_event_attr what;
    std::memset(&what, 0, sizeof what);
    what.size = sizeof what;
    what.type = PERF_TYPE_HARDWARE;
    what.config = PERF_COUNT_HW_INSTRUCTIONS;
    what.exclude_kernel = 1;
    what.exclude_hv = 1;
    fd_ = static_cast<int>(::syscall(SYS_perf_event_open, &what, 0, -1, -1, 0));
#endif
  }
  ~instruction_counter() {
#ifdef __linux__
    if (fd_ >= 0)
      (void)::close(fd_);
#endif
  }
  instruction_counter(const instruction_counter&) = delete;
  instruction_counter& operator=(const instruction_counter&) = delete;

  [[nodiscard]] bool counts() const noexcept { return fd_ >= 0; }
  [[nodiscard]] std::uint64_t now() const noexcept {
    std::uint64_t value = 0;
#ifdef __linux__
    if (::read(fd_, &value, sizeof value) != sizeof value)
      return 0;
#endif
    return value;
  }

private:
  int fd_ = -1;
};

// Room for one request at a time and both sides' three streams.
using small_storage = quic::connection_storage<8, 1024, 2048, 16>;

quic::config small_config(fixture& fx) {
  quic::config cfg = fx.qcfg();
  cfg.max_streams_bidi = 1;
  cfg.max_streams_uni = 3;
  return cfg;
}

// One connection of the server's.
struct place {
  explicit place(std::uint8_t seed) : tls({.side = quic::role::server, .seed = seed}) {}
  small_storage memory;
  quic::connection conn{memory.memory()};
  quic::testing::fake_tls tls;
};

// One client: it asks "/" and keeps its connection.
struct visitor {
  visitor(fixture& fx, io::ipv4_endpoint where, std::uint8_t seed)
      : sock(*socket_t::bind(fx.net, where)), tls({.seed = seed}) {
    app.close_when_done = false;
    app.requests.push_back(get("/"));
  }
  socket_t sock;
  small_storage memory;
  quic::connection conn{memory.memory()};
  quic::testing::fake_tls tls;
  h3::testing::client app;
  bool done = false;
};

// A server with `count` connections, each of which has had one answer.
template <class Handler>
struct crowd {
  crowd(std::size_t count, Handler& handler, h3::server_config with = {}) : config(with) {
    for (std::size_t i = 0; i < count; ++i) {
      places.push_back(std::make_unique<place>(static_cast<std::uint8_t>(i)));
      slots.push_back(&places.back()->conn);
    }
    ep.emplace(
        quic::endpoint_config{
            .connection = small_config(fx),
            .tls = {this,
                    [](void* self, std::size_t slot) noexcept -> quic::tls_session* {
                      auto& tls = static_cast<crowd*>(self)->places[slot]->tls;
                      tls = quic::testing::fake_tls({.side = quic::role::server, .seed = 9});
                      return &tls;
                    }}},
        std::span<quic::connection* const>(slots), std::span(closed));
    server.emplace(ss, fx.ex, fx.datagrams, responses, handler, fx.memory, config, stats, dstats,
                   frames);
    fx.ex.spawn(serve(*server, *ep, stop.token(), served));
  }
  ~crowd() {
    stop.request_cancel();
    (void)fx.run_until([this] { return served; }, time::seconds(60));
    (void)fx.shutdown();
  }
  static task<void> visit(crowd& all, visitor& v) {
    quic::driver_stats st;
    quic::driver<socket_t, exec::executor> d(v.sock, all.fx.ex, all.visitor_datagrams, st);
    if (v.conn.connect(small_config(all.fx), v.tls, quic::to_path(all.fx.server_ep),
                       all.fx.ex.now()))
      co_await d.run(v.conn, v.app, all.fx.stop.token());
    v.done = true;
  }
  visitor& comes() {
    const std::size_t i = visitors.size();
    const io::ipv4_endpoint where{
        io::ipv4_address::from_octets(10, 0, 0, static_cast<std::uint8_t>(2 + i % 250)),
        static_cast<std::uint16_t>(1000 + i)};
    visitors.push_back(std::make_unique<visitor>(fx, where, static_cast<std::uint8_t>(i)));
    fx.ex.spawn(visit(*this, *visitors.back()));
    return *visitors.back();
  }
  // One for each slot, the next one once `arrived()` counts the one before.
  template <class Arrived>
  void all_come(Arrived arrived) {
    for (std::size_t i = 0; i < places.size(); ++i) {
      (void)comes();
      REQUIRE(fx.run_until([&] { return arrived() == i + 1; }));
    }
  }
  // One more request on connection `at`, up to its answer.
  void ask(std::size_t at) {
    auto& asked = visitors[at]->app.requests;
    asked.push_back(get("/again"));
    (void)places[at]->conn.ping(); // so that the quiet client looks at what it has to ask
    server->datagram_driver().wake(places[at]->conn);
    REQUIRE(fx.run_until([&] { return asked.back().done; }));
    CHECK_EQ(asked.back().status, 200u);
  }

  fixture fx;
  h3::server_config config;
  paged_buffer_pool<> visitor_datagrams{2048}, responses{1024};
  std::vector<std::unique_ptr<place>> places;
  std::vector<quic::connection*> slots;
  std::vector<std::unique_ptr<visitor>> visitors;
  std::array<quic::closed_connection, 2> closed; // so a slot that closes can be taken at once
  std::optional<quic::endpoint> ep;
  socket_t ss{*socket_t::bind(fx.net, fx.server_ep)};
  h3::server_stats stats{};
  quic::driver_stats dstats{};
  alloc::default_pool frames{};
  io::cancel_source stop;
  std::optional<h3::server<socket_t, exec::executor, Handler>> server;
  bool served = false;
};

task<void> rest(exec::executor& ex, time::duration span, bool& over) {
  co_await io::pause_until(ex, ex.now() + span, io::cancel_token{});
  over = true;
}
// What an exchange leaves to be done (acknowledgements, retired IDs) is done.
template <class Handler>
void quiet(crowd<Handler>& all) {
  bool over = false;
  all.fx.ex.spawn(rest(all.fx.ex, time::milliseconds(300), over));
  REQUIRE(all.fx.run_until([&] { return over; }));
}

constexpr std::size_t asked_of = 10; // of as many connections

std::uint64_t instructions_of_requests(const instruction_counter& counter, std::size_t count,
                                       const h3::server_config& cfg) {
  buffered_handler h;
  crowd<buffered_handler> all(count, h, cfg);
  all.all_come([&] { return all.stats.responses; });
  quiet(all);
  REQUIRE(all.server->sessions() == count);
  all.ask(0); // what is made once
  quiet(all);
  const std::uint64_t before = counter.now();
  for (std::size_t i = 0; i < asked_of; ++i)
    all.ask(i * (count / asked_of));
  return counter.now() - before;
}

} // namespace

TEST_CASE("http3 server: a request costs the same with a thousand connections as with ten") {
  const instruction_counter counter;
  if (!counter.counts())
    SKIP("no counter of instructions here");
  h3::server_config bounded; // each with its deadline, and its address counted
  bounded.idle_timeout = time::seconds(100);
  bounded.stall_timeout = time::seconds(50);
  bounded.max_connections_per_address = 1000;
  const std::uint64_t few = instructions_of_requests(counter, 10, bounded);
  const std::uint64_t many = instructions_of_requests(counter, 1000, bounded);
  REQUIRE(few != 0);
  // A request takes the server four turns or more. One look at each connection in one turn,
  // three instructions with its loop, would be 3,000; the longer way through the timers'
  // and the addresses' trees is some hundreds.
  const std::uint64_t more = many > few ? (many - few) / asked_of : 0;
  CHECK_EQ(more < 3000 ? 0 : more, 0u);
}

namespace {

struct waiting {
  exec::executor* ex = nullptr;
  std::size_t running = 0;
  vtr::task<void> operator()(const http::request& rq, http::response& rs) {
    ++running;
    co_await io::pause_until(*ex, ex->now() + time::seconds(100), rq.stop());
    --running;
    (void)rs.write("late");
  }
};

// Deaf to its stop: the first request's answer comes after a second.
struct slow_first {
  exec::executor* ex = nullptr;
  std::size_t started = 0, ended = 0;
  vtr::task<void> operator()(const http::request&, http::response& rs) {
    if (++started == 1)
      co_await io::pause_until(*ex, ex->now() + time::seconds(1), io::cancel_token{});
    (void)rs.write("answer");
    ++ended;
  }
};

} // namespace

TEST_CASE("http3 server: a client that takes the slot of one that closed is served while the "
          "first one's handler still runs") {
  // The server hears of the end in a turn, or the next client is there before that turn.
  for (const bool turned : {true, false}) {
    slow_first h;
    crowd<slow_first> all(1, h);
    h.ex = &all.fx.ex;
    visitor& first = all.comes();
    REQUIRE(all.fx.run_until([&] { return h.started == 1; }));
    quiet(all);
    quic::connection& slot = all.places[0]->conn;
    const quic::connection_user* const its_user = slot.user();
    REQUIRE(its_user != nullptr);
    slot.close(h3::code(h3::error_code::no_error));
    if (turned) {
      all.server->datagram_driver().wake(slot);
      REQUIRE(
          all.fx.run_until([&] { return first.conn.state() != quic::conn_state::established; }));
      CHECK(slot.user() == nullptr);
    } else {
      CHECK(slot.user() == its_user);
    }
    visitor& second = all.comes();
    REQUIRE(all.fx.run_until([&] { return second.app.requests[0].done; }, time::milliseconds(500)));
    CHECK_EQ(all.ep->statistics().retired, 1u);
    CHECK_EQ(second.app.requests[0].status, 200u);
    CHECK_EQ(h.ended, 1u); // the second's: the first's still runs
    CHECK_EQ(all.server->sessions(), 2u);
    CHECK(slot.user() != nullptr);
    CHECK(slot.user() != its_user);
    REQUIRE(all.fx.run_until([&] { return h.ended == 2; }));
    quiet(all);
    CHECK_EQ(all.server->sessions(), 1u);
    auto& asked = second.app.requests;
    asked.push_back(get("/again"));
    (void)slot.ping();
    all.server->datagram_driver().wake(slot);
    REQUIRE(all.fx.run_until([&] { return asked.back().done; }));
    CHECK_EQ(asked.back().status, 200u);
  }
}

TEST_CASE("http3 server: its end with a thousand connections open and a request on each ends "
          "every handler and leaves no connection a user") {
  heap_meter meter;
  waiting h;
  h3::server_config cfg;
  cfg.drain_timeout = time::milliseconds(100);
  cfg.idle_timeout = time::seconds(100);
  crowd<waiting> all(1000, h, cfg);
  h.ex = &all.fx.ex;
  all.fx.memory.take = meter_take;
  all.fx.memory.give = meter_give;
  all.fx.memory.ctx = &meter;
  all.fx.memory.keep_spare = false;
  all.all_come([&] { return h.running; });
  CHECK_EQ(all.server->sessions(), 1000u);
  std::size_t with_user = 0;
  for (const auto& each : all.places)
    with_user += each->conn.user() != nullptr ? 1 : 0;
  CHECK_EQ(with_user, 1000u);
  all.stop.request_cancel();
  REQUIRE(all.fx.run_until([&] { return all.served; }));
  CHECK_EQ(h.running, 0u);
  CHECK_EQ(all.server->sessions(), 0u);
  with_user = 0;
  for (const auto& each : all.places)
    with_user += each->conn.user() != nullptr ? 1 : 0;
  CHECK_EQ(with_user, 0u);
  CHECK_EQ(meter.out, 0u);
}
