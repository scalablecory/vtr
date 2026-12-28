// A program that looks a name up again and again, stopped at every 5 ms, or given other servers
// then: on the native stack over a slow simulated segment, past a silent server to one whose
// answers are truncated, so over TCP too. After a stop every buffer, socket and connection is
// back. Then what servers and strangers can make a lookup do: a flood of forged answers, servers
// that fail for ever, addresses no server may have, the largest configuration, a year.
#include <array>
#include <coroutine>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <type_traits>
#include <vector>
#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/net/testing/stop_sweep.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using dns::testing::server_script;
using net::testing::addr;

namespace {

using frame_count = vtr::testing::counting_frames;
using streams = net::legacy::tcp_stream_source;
using sockets = net::legacy::udp_socket_source;
// No cache: each lookup asks.
using asking_resolver = dns::resolver<sockets, exec::executor, 0, frame_count, streams>;

task<void> serve_udp(net::stack& host, server_script& script, io::cancel_token stop) {
  fixed_buffer_pool<2048, 4> buffers;
  auto socket = host.udp_bind(dns::server_port);
  co_await dns::testing::serve(socket, buffers, script, stop);
}

// One connection's query, answered in full from `script`'s table.
task<void> answer_tcp(net::legacy::tcp_stream& stream, buffer_pool& buffers,
                      const server_script& script, io::cancel_token stop) {
  lease in = buffers.try_acquire();
  while (in.size() < 2 || in.size() < 2u + load_be16(in.bytes().data())) {
    auto got = co_await stream.read(std::move(in), stop);
    in = std::move(got.buffer);
    if (!got.status || *got.status == 0)
      co_return;
  }
  dns::reader r(in.bytes().subspan(2));
  const auto h = r.read_header();
  dns::reader::question q;
  if (!h || !r.read_question(q))
    co_return;
  server_script full = script;
  full.mode = server_script::reply::answer;
  lease out = buffers.try_acquire();
  const std::size_t size = dns::testing::build_reply(full, h->id, q, out.spare().subspan(2));
  store_be16(out.spare().data(), static_cast<std::uint16_t>(size));
  out.commit(static_cast<std::uint32_t>(size + 2));
  (void)co_await io::write_all(stream, std::move(out), stop, io::write_option::flush);
  in.clear();
  (void)co_await stream.read(std::move(in), stop); // until the client closes
}
task<void> serve_tcp(net::stack& host, const server_script& script, io::cancel_token stop) {
  fixed_buffer_pool<2048, 4> buffers;
  auto listener = net::legacy::tcp_listen(host, dns::server_port);
  VTR_ASSERT(listener.has_value());
  while (!stop.requested()) {
    auto stream = co_await listener->accept(stop);
    if (stream)
      co_await answer_tcp(*stream, buffers, script, stop);
  }
}

// How many of `from` can be taken at once; all are given back.
std::size_t free_buffers(buffer_pool& from) {
  std::vector<lease> taken;
  for (lease l = from.try_acquire(); !l.empty(); l = from.try_acquire()) {
    VTR_ASSERT(taken.size() < 100);
    taken.push_back(std::move(l));
  }
  return taken.size();
}
std::size_t free_sockets(sockets& from) {
  std::vector<sockets::socket_type> taken;
  for (auto s = from.open(); s; s = from.open()) {
    VTR_ASSERT(taken.size() < 1000);
    taken.push_back(std::move(*s));
  }
  return taken.size();
}

// Host 1 looks www.test up, 50 ms after each answer again, at hosts 2 (`first`) and 3, who
// answers over TCP alone. 20 ms each way.
struct asking_world {
  explicit asking_world(server_script::reply first = server_script::reply::silent) {
    sim.seg.config().latency = milliseconds(20);
    for (std::size_t i = 0; i < 2; ++i) {
      scripts[i].hosts[0] = {"www.test", addr(80), 300};
      sim.ex.spawn(serve_udp(*hosts[i], scripts[i], servers_stop.token()));
      sim.ex.spawn(serve_tcp(*hosts[i], scripts[i], servers_stop.token()));
    }
    scripts[0].mode = first;
    scripts[1].mode = server_script::reply::truncated;
    set_servers({addr(2), addr(3)});
    sockets_at_start = free_sockets(source);
  }
  ~asking_world() {
    servers_stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  void set_servers(std::initializer_list<io::ipv4_address> addresses) {
    std::vector<io::ipv4_endpoint> list;
    for (const auto a : addresses)
      list.push_back({a, 0});
    resolver.set_servers(list);
  }

  auto& network() { return sim; }
  task<void> run(io::cancel_token stop) {
    in_a_row = 0;
    while (!stop.requested()) {
      last = (co_await resolver.resolve("www.test", dns::type_a, stop)).code;
      in_a_row = last == dns::status::ok ? in_a_row + 1 : 0;
      (void)co_await io::pause_until(sim.ex, sim.ex.now() + milliseconds(50), stop);
    }
  }
  std::string left() {
    if (free_buffers(pool) != 4)
      return "a buffer is not back";
    if (free_sockets(source) != sockets_at_start)
      return "a socket is open";
    if (client.connections_in_use() != 0)
      return "a connection is left";
    if (frames.in_use() != 0)
      return "a frame is left";
    return last == dns::status::ok || last == dns::status::canceled ? "" : "a lookup failed";
  }
  std::string works() const { return in_a_row >= 2 ? "" : "the last lookups failed"; }

  // Looks the name up once with `asked`; `took` is how long that was.
  dns::result look(auto& asked, duration within = seconds(600)) {
    dns::result out;
    const instant start = sim.ex.now();
    const bool ended = sim.run(
        [](auto& r, dns::result* to) -> task<void> {
          *to = co_await r.resolve("www.test", dns::type_a);
        }(asked, &out),
        within);
    VTR_ASSERT(ended);
    took = sim.ex.now() - start;
    return out;
  }

  net::testing::sim_network sim;
  net::stack& client = sim.add_host(1).net;
  std::array<net::stack*, 2> hosts{&sim.add_host(2).net, &sim.add_host(3).net};
  std::array<server_script, 2> scripts{};
  io::cancel_source servers_stop;
  fixed_buffer_pool<2048, 4> pool;
  sockets source{net::udp_socket_source{&client}};
  streams connections{net::tcp_stream_source{&client}};
  frame_count frames;
  dns::config cfg{.seed = random::key{7, 7}, .timeout = milliseconds(300)};
  asking_resolver resolver{source, connections, sim.ex, pool, cfg, frames};
  std::size_t sockets_at_start = 0;
  dns::status last = dns::status::ok;
  unsigned in_a_row = 0; // lookups that found the name since one that did not
  duration took{};
};

// Past the first lookup's end: 300 ms of silence, 80 ms to the truncated answer, 80 ms of TCP
// and the pause. A closed connection is gone after its TIME-WAIT.
constexpr net::testing::sweep_plan plan{.length = milliseconds(600),
                                        .step = milliseconds(5),
                                        .bound = milliseconds(1),
                                        .settle = seconds(5),
                                        .arrival = seconds(300)};

} // namespace

TEST_CASE("dns sweep: a lookup stopped at any moment ends at once with its buffers, socket and "
          "connection back, and the next ones work") {
  const auto r = net::testing::sweep_stops([] { return std::make_unique<asking_world>(); }, plan);
  CHECK_EQ(r.failure, std::string());
  CHECK_EQ(r.moments, 121u);
}

namespace {
// A coroutine that its owner may destroy while it waits.
struct dropped {
  struct promise_type : vtr::async_frame {
    dropped get_return_object() {
      return dropped{std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    static std::suspend_never initial_suspend() noexcept { return {}; }
    static std::suspend_always final_suspend() noexcept { return {}; }
    static void return_void() noexcept {}
    static void unhandled_exception() { throw; }
  };
  explicit dropped(std::coroutine_handle<promise_type> made) : handle(made) {}
  dropped(const dropped&) = delete;
  ~dropped() { handle.destroy(); }
  std::coroutine_handle<promise_type> handle;
};
dropped look_until_dropped(auto& asked, bool* ended) {
  (void)co_await asked.resolve("www.test", dns::type_a);
  *ended = true;
}
} // namespace

TEST_CASE("dns sweep: a lookup whose task is destroyed at any moment leaves no buffer, socket or "
          "connection, and the next one works, whatever the order of the servers") {
  const auto drop_at = [](duration moment, auto of) {
    asking_world world;
    typename decltype(of)::type asked(world.source, world.connections, world.sim.ex, world.pool,
                                      world.cfg, world.frames);
    const std::array<io::ipv4_endpoint, 2> servers{{{addr(2), 0}, {addr(3), 0}}};
    asked.set_servers(servers);
    bool ended = false;
    {
      const dropped looking = look_until_dropped(asked, &ended);
      net::testing::detail::run_for(world.sim, moment);
    }
    net::testing::detail::run_for(world.sim, plan.arrival);
    CHECK_EQ(world.left(), std::string());
    CHECK(world.look(asked).code == dns::status::ok);
    return ended;
  };
  using in_turn = dns::resolver<sockets, exec::executor, 0, frame_count, streams, dns::silent_last>;
  unsigned ended = 0;
  for (duration moment{}; moment < plan.length; moment += milliseconds(10)) {
    ended += drop_at(moment, std::type_identity<asking_resolver>{}) ? 1 : 0;
    ended += drop_at(moment, std::type_identity<in_turn>{}) ? 1 : 0;
  }
  CHECK(ended > 0);   // the last moments are past the lookup's end
  CHECK(ended < 60u); // of 120, and the first ones are not
}

namespace {
// Says that its answer is truncated, 400 ms after the first query: past the first wait.
task<void> truncate_late(net::stack& host, exec::executor& ex, unsigned* queries,
                         io::cancel_token stop) {
  auto socket = host.udp_bind(dns::server_port);
  fixed_buffer_pool<2048, 8> buffers;
  server_script cut{.mode = server_script::reply::truncated};
  instant from{};
  while (!stop.requested()) {
    auto got = co_await socket.receive_from(buffers.try_acquire(), stop);
    if (!got.status)
      continue;
    if (++*queries == 1)
      from = ex.now();
    dns::reader in(got.buffer.bytes());
    const auto header = in.read_header();
    dns::reader::question question;
    VTR_ASSERT(header && in.read_question(question));
    if (*queries == 1)
      co_await io::pause_until(ex, from + milliseconds(400), stop);
    lease out = buffers.try_acquire();
    out.commit(static_cast<std::uint32_t>(
        dns::testing::build_reply(cut, header->id, question, out.spare())));
    (void)co_await socket.send_to(std::move(out), got.status->source);
  }
}
void late_truncation(auto of) {
  unsigned queries = 0;
  asking_world world;
  net::stack& slow = world.sim.add_host(4).net;
  world.sim.ex.spawn(truncate_late(slow, world.sim.ex, &queries, world.servers_stop.token()));
  world.sim.ex.spawn(serve_tcp(slow, world.scripts[0], world.servers_stop.token()));
  typename decltype(of)::type asked(world.source, world.connections, world.sim.ex, world.pool,
                                    world.cfg, world.frames);
  const io::ipv4_endpoint server{addr(4), 0};
  asked.set_servers({&server, 1});
  CHECK(world.look(asked).code == dns::status::ok);
  CHECK_EQ(queries, 2u);
  CHECK_EQ(asked.tcp_stats().queries, 1u);
  CHECK(world.took < milliseconds(600)); // the first question's answer, and TCP's two trips
  net::testing::detail::run_for(world.sim, plan.arrival);
  CHECK_EQ(world.left(), std::string());
}
} // namespace

TEST_CASE("dns sweep: a truncated answer that comes after the server was asked again is asked for "
          "over TCP, once") {
  late_truncation(std::type_identity<asking_resolver>{});
  late_truncation(
      std::type_identity<
          dns::resolver<sockets, exec::executor, 0, frame_count, streams, dns::silent_last>>{});
}

TEST_CASE("dns sweep: other servers given at any moment of a lookup are the ones asked after") {
  const auto r = net::testing::sweep_events(
      [] { return std::make_unique<asking_world>(server_script::reply::server_failure); }, plan,
      [](asking_world& world) {
        world.set_servers({addr(3)});
        world.scripts[0].mode = server_script::reply::silent;
        world.scripts[0].queries = 0;
        world.scripts[1].mode = server_script::reply::answer;
      });
  CHECK_EQ(r.failure, std::string());
  CHECK_EQ(r.moments, 121u);
}

TEST_CASE("dns sweep: a frame refused, whichever it is, ends the lookup with an exception and "
          "leaves nothing; the next one works") {
  bool refused = true;
  std::size_t nth = 0;
  for (; refused; ++nth) {
    REQUIRE(nth < 100);
    asking_world world(server_script::reply::server_failure);
    world.frames.refuse_after = nth;
    world.frames.refusals = 1;
    bool threw = false;
    dns::status code = dns::status::timed_out;
    const auto look = [](asking_world& w, bool* thrown, dns::status* out) -> task<void> {
      try {
        // Through a pointer that Clang cannot see through, or it would elide the frame.
        task<dns::result> (asking_resolver::* volatile resolve)(
            const char*, std::uint16_t, io::cancel_token) = &asking_resolver::resolve;
        *out = (co_await (w.resolver.*resolve)("www.test", dns::type_a, {})).code;
      } catch (const vtr::out_of_space&) {
        *thrown = true;
      }
    };
    REQUIRE(world.sim.run(look(world, &threw, &code), seconds(60)));
    refused = world.frames.refused != 0;
    world.frames.refusals = 0;
    CHECK_EQ(threw, refused);
    if (refused)
      REQUIRE(world.sim.run(look(world, &threw, &code), seconds(60)));
    CHECK(code == dns::status::ok);
    net::testing::detail::run_for(world.sim, plan.arrival);
    CHECK_EQ(world.left(), std::string());
  }
  CHECK(nth >= 2);
}

namespace {
// Answers each query with a forgery every millisecond until the next query or `stop`: the
// right server, port and question under other IDs, and another address.
task<void> forge(net::stack& host, exec::executor& ex, unsigned* forged, io::cancel_token stop) {
  auto socket = net::legacy::udp_bind(host, dns::server_port);
  VTR_ASSERT(socket.has_value());
  fixed_buffer_pool<2048, 8> buffers;
  server_script lies;
  lies.hosts[0] = {"www.test", addr(66), 300};
  auto got = co_await socket->receive_from(buffers.try_acquire(), stop);
  dns::reader r(got.buffer.bytes());
  const auto h = r.read_header();
  dns::reader::question q;
  if (!got.status || !h || !r.read_question(q))
    co_return;
  while (!stop.requested()) {
    lease out = buffers.try_acquire();
    const auto id = static_cast<std::uint16_t>(h->id + 1 + *forged % 65535);
    out.commit(static_cast<std::uint32_t>(dns::testing::build_reply(lies, id, q, out.spare())));
    (void)co_await socket->send_to(std::move(out), got.status->source, stop);
    ++*forged;
    (void)co_await io::pause_until(ex, ex.now() + milliseconds(1), stop);
  }
}
} // namespace

TEST_CASE("dns sweep: a thousand forged answers a second do not lengthen a server's wait, and "
          "the next server's answer is taken") {
  unsigned forged = 0; // these two outlive the world, whose end waits for its tasks
  io::cancel_source stop;
  asking_world world;
  net::stack& forger = world.sim.add_host(4).net;
  world.sim.ex.spawn(forge(forger, world.sim.ex, &forged, stop.token()));
  world.scripts[1].mode = server_script::reply::answer;
  world.set_servers({addr(4), addr(3)});
  const auto found = world.look(world.resolver);
  stop.request_cancel();
  CHECK(found.code == dns::status::ok);
  CHECK(found.v4(0) == addr(80));
  CHECK(world.resolver.stats().ignored > 150);
  CHECK_EQ(world.resolver.stats().timeouts, 1u);
  CHECK(world.took >= milliseconds(300));
  CHECK(world.took < milliseconds(400));
  CHECK_EQ(free_buffers(world.pool), 4u);
}

TEST_CASE("dns sweep: a server at an address that none can have costs its wait at most, and the "
          "next is asked") {
  for (const io::ipv4_address unusable :
       {io::ipv4_address{}, io::ipv4_address{0xffffffff}, io::ipv4_address{0xe00000fb},
        io::ipv4_address{0x7f000001}, addr(1)}) { // any, broadcast, a group, loopback, its own
    asking_world world;
    world.set_servers({unusable, addr(3)});
    const auto found = world.look(world.resolver);
    CHECK(found.code == dns::status::ok);
    CHECK(world.took <= milliseconds(600));
  }
}

TEST_CASE("dns sweep: with the longest wait and the most rounds, each answer is read, though the "
          "wait doubles each round") {
  asking_world world(server_script::reply::silent);
  dns::config cfg = world.cfg;
  cfg.attempts = dns::config::max_attempts;
  cfg.timeout = duration::max() / 2 + seconds(1); // twice that is more than there is
  dns::resolver asked(world.source, world.sim.ex, world.pool, cfg);
  const io::ipv4_endpoint server{addr(2), 0};
  asked.set_servers({&server, 1});
  world.sim.ex.spawn([](asking_world& in, duration after) -> task<void> {
    co_await io::pause_until(in.sim.ex, in.sim.ex.now() + after, in.servers_stop.token());
    in.scripts[0].mode = server_script::reply::answer;
  }(world, cfg.timeout - seconds(1)));
  CHECK(world.look(asked, duration::max()).code == dns::status::ok);
  CHECK_EQ(asked.stats().timeouts, 1u);
}

TEST_CASE("dns sweep: a lookup an hour for a year asks each time and leaves nothing") {
  asking_world world(server_script::reply::answer);
  dns::resolver asked(world.source, world.sim.ex, world.pool, world.cfg);
  const io::ipv4_endpoint server{addr(2), dns::server_port};
  asked.set_servers(std::span(&server, 1));
  constexpr unsigned hours = 365 * 24;
  unsigned found = 0;
  for (unsigned hour = 0; hour < hours; ++hour) {
    found += world.look(asked).code == dns::status::ok ? 1 : 0;
    net::testing::detail::run_for(world.sim, seconds(3600));
  }
  CHECK_EQ(found, hours);
  CHECK_EQ(asked.stats().queries, hours);
  CHECK_EQ(world.left(), std::string());
}
