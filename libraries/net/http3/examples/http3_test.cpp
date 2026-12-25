// A test of station.hpp's handler over HTTP/3 without a network, TLS or a real clock: the
// HTTP/3 server on simulated datagrams that lose and reorder from a fixed seed, on virtual
// time, QUIC's handshake from its test double, asked by this library's test client.
// guide: bench
#include "station.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <memory>
#include <print>
#include <string>
#include <vtr/exec/executor.hpp>
#include <vtr/http3/server.hpp>
#include <vtr/http3/testing/client.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/quic/testing/fake_tls.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

namespace {

namespace quic = vtr::quic;
namespace http3 = vtr::http3;
using socket_t = vtr::sim::legacy::datagram_socket;
using storage = quic::connection_storage<16, 8192, 4096, 64>;

// A simulated network that loses 5 % of the datagrams and delays the rest by 5 to 25 ms,
// its clock, the memory, and both ends' QUIC connections with the handshake's double.
struct bench {
  vtr::sim::world world{1}; // the seed: the same losses on every run
  vtr::sim::io_backend backend{world};
  vtr::sim::datagram_network network{
      backend,
      {.latency = vtr::time::milliseconds(5), .jitter = vtr::time::milliseconds(20), .loss = 0.05}};
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::random::seeded_source entropy{1};
  std::array<std::byte, 32> reset_key{};
  vtr::paged_buffer_pool<> datagrams{2048};
  vtr::paged_buffer_pool<> answers{4096};
  vtr::alloc::page_supply memory; // the heap: HTTP/3 state, each request's arena
  vtr::io::cancel_source stop;    // ends the server

  std::unique_ptr<storage> server_storage = std::make_unique<storage>();
  quic::connection server_connection{server_storage->memory()};
  quic::connection* slots[1] = {&server_connection};
  quic::testing::fake_tls server_tls{{.side = quic::role::server, .seed = 2}};
  std::unique_ptr<storage> client_storage = std::make_unique<storage>();
  quic::connection client_connection{client_storage->memory()};
  quic::testing::fake_tls client_tls{{.seed = 3}};

  quic::config config() {
    return {.entropy = vtr::random::entropy_ref(entropy), .static_key = reset_key};
  }
  static quic::tls_session* make(void* self, std::size_t) noexcept {
    return &static_cast<bench*>(self)->server_tls;
  }

  // Runs the executor and the world until `done` holds, or until nothing is left to happen
  // or a minute of virtual time has gone: false then.
  template <class Done>
  bool run_until(Done done) {
    const vtr::time::instant end = world.now() + vtr::time::seconds(60);
    while (!done()) {
      bool moved = executor.fire_timers() > 0;
      moved |= executor.run_ready(64) > 0;
      moved |= world.poll();
      if (moved)
        continue;
      const vtr::time::instant next = std::min(executor.next_timer(), world.next_event());
      if (next == vtr::time::instant::max() || next > end)
        return false;
      world.wait(next);
    }
    return true;
  }
};
// guide: end

// guide: ask
// The server's side, a task of its own until `stop`.
vtr::task<void> serve(http3::server<socket_t, vtr::exec::executor, station>& server,
                      quic::endpoint& endpoint, vtr::io::cancel_token stop) {
  co_await server.serve(endpoint, stop);
}

// The client's side: a QUIC connection driven by its own driver, the test client its
// application, which sends every request at once and reads each answer whole.
vtr::task<void> ask(bench& sim, socket_t& socket, vtr::io::ipv4_endpoint server,
                    http3::testing::client& client, bool& done) {
  quic::driver_stats stats;
  quic::driver<socket_t, vtr::exec::executor> driver(socket, sim.executor, sim.datagrams, stats);
  if (!sim.client_connection.connect(sim.config(), sim.client_tls, quic::to_path(server),
                                     sim.executor.now()))
    std::println("connect refused: the config does not fit the storage");
  else // until the client closes, once every answer is in, or the idle timeout
    co_await driver.run(sim.client_connection, client, sim.stop.token());
  done = true;
}
// guide: end

} // namespace

// guide: test
int main() {
  bench sim; // on the stack: the connections' storage is on the heap
  quic::endpoint endpoint(
      quic::endpoint_config{.connection = sim.config(), .tls = {&sim, &bench::make}}, sim.slots);
  const vtr::io::ipv4_endpoint server_address{vtr::io::ipv4_address::from_octets(10, 0, 0, 1), 443};
  auto server_socket = socket_t::bind(sim.network, server_address);
  auto client_socket =
      socket_t::bind(sim.network, {vtr::io::ipv4_address::from_octets(10, 0, 0, 2), 50000});
  if (!server_socket || !client_socket)
    return 1;
  station handler;
  const http3::server_config config;
  http3::server_stats stats;
  quic::driver_stats driver_stats;
  http3::server<socket_t, vtr::exec::executor, station> server(
      *server_socket, sim.executor, sim.datagrams, sim.answers, handler, sim.memory, config, stats,
      driver_stats);
  if (!sim.executor.spawn(serve(server, endpoint, sim.stop.token())))
    return 1; // no memory for the task's frame

  // What to ask, and the status each answer must have.
  struct expected {
    const char* method;
    const char* path;
    std::uint16_t status;
  };
  constexpr expected asked[] = {{"GET", "/reading", 200},
                                {"GET", "/log?rows=3", 200},
                                {"GET", "/log?rows=100000", 200},
                                {"GET", "/weather", 404},
                                {"POST", "/reading", 405}};
  http3::testing::client client;
  for (const expected& e : asked) {
    http3::testing::exchange x;
    x.method = e.method;
    x.path = e.path;
    x.authority = "station.local";
    client.requests.push_back(std::move(x));
  }
  bool done = false;
  if (!sim.executor.spawn(ask(sim, *client_socket, server_address, client, done)) ||
      !sim.run_until([&] { return done; })) {
    std::println("the client did not end");
    return 1;
  }
  std::string log; // what /log?rows=100000 must be, row by row
  for (std::uint64_t row = 0; row < 100000; ++row)
    log += std::format("{},{}.{}\n", row, 15 + row % 10, row % 7);
  int wrong = 0;
  for (std::size_t i = 0; i < std::size(asked); ++i) {
    const http3::testing::exchange& x = client.requests[i];
    const bool right = x.done && !x.reset && x.status == asked[i].status &&
                       (x.path != "/log?rows=100000" || x.response_body == log);
    wrong += right ? 0 : 1;
    std::println("{} {}: {}, {} bytes, first: \"{}\"{}", x.method, x.path, x.status,
                 x.response_body.size(), x.response_body.substr(0, x.response_body.find('\n')),
                 right ? "" : " (wrong)");
  }
  sim.stop.request_cancel(); // the server ends, then its connection's tasks
  if (!sim.run_until([&] { return sim.executor.stats().live_tasks == 0; })) {
    std::println("the server did not end");
    return 1;
  }
  std::println("server: {} requests, {} responses; datagrams lost and sent again: {}",
               stats.requests, stats.responses,
               sim.server_connection.statistics().lost_packets > 0 ? "some" : "none");
  return wrong == 0 ? 0 : 1;
}
// guide: end
