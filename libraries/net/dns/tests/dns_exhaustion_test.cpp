// A lookup that finds no buffer or no socket: it ends at once with no_resources, whichever of
// its steps met it, and asks no further server (decision 0124 item 3). Only a question for which
// the stack or its network card has no room is sent again. On the native stack over
// a simulated segment, through a socket source that runs short when the case says so. And the
// ways to make a resolver without naming its types.
#include <array>
#include <cstddef>
#include <cstring>
#include <span>
#include <type_traits>
#include <vector>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/full_card.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using dns::testing::server_script;
using net::testing::addr;

namespace {

// What runs short, and on which query (1 is the first); 0 is never.
struct shortage {
  unsigned no_socket = 0;        // open() finds no socket
  instant sends_refused_until{}; // on every query: a send before it finds no room in the stack
  io::error refusal = io::error::no_buffer_space; // what it says then
  unsigned receive_refused = 0;                   // the receive does
  unsigned pool_empty_after = 0; // somebody takes every buffer once the query has left
  // The answer comes in the socket's own buffer, as concepts.hpp allows, and somebody takes
  // the pool's.
  unsigned pool_empty_at_answer = 0;
  unsigned broken = 0; // no shortage: every receive on this socket fails
};

// The native stack's sockets, with a shortage.
struct short_sockets {
  using native = net::legacy::udp_socket_source;
  struct socket_type {
    using endpoint_type = io::ipv4_endpoint;
    native::socket_type inner;
    short_sockets* owner;
    unsigned query; // which of the source's sockets this is

    using sent_type = io::completion<std::size_t>;
    using received_type = io::completion<io::datagram_info<endpoint_type>>;

    auto send_to(vtr::lease buffer, endpoint_type to, io::cancel_token stop = {}) {
      return io::make_legacy_op([&] { return send(std::move(buffer), to, stop); });
    }
    auto receive_from(vtr::lease buffer, io::cancel_token stop = {}) {
      return io::make_legacy_op([&] { return receive(std::move(buffer), stop); });
    }
    task<sent_type> send(vtr::lease buffer, endpoint_type to, io::cancel_token stop) {
      if (owner->clock->now() < owner->when.sends_refused_until) {
        ++owner->refused;
        co_return sent_type{std::unexpected(owner->when.refusal), std::move(buffer)};
      }
      auto done = co_await inner.send_to(std::move(buffer), to, stop);
      ++owner->sent;
      if (query == owner->when.pool_empty_after) {
        done.buffer = {};
        owner->take_all();
      }
      co_return done;
    }
    task<received_type> receive(vtr::lease buffer, io::cancel_token stop) {
      if (query == owner->when.receive_refused)
        co_return received_type{std::unexpected(io::error::no_buffer_space), std::move(buffer)};
      if (query == owner->when.broken)
        co_return received_type{std::unexpected(io::error::network_unreachable), std::move(buffer)};
      auto done = co_await inner.receive_from(std::move(buffer), stop);
      if (query == owner->when.pool_empty_at_answer) {
        auto mine = owner->own.try_acquire();
        const auto answer = done.buffer.bytes();
        std::memcpy(mine.append(static_cast<std::uint32_t>(answer.size())).data(), answer.data(),
                    answer.size());
        done.buffer = std::move(mine);
        owner->take_all();
      }
      co_return done;
    }
    endpoint_type local_endpoint() { return inner.local_endpoint(); }
  };

  io::result<socket_type> open() {
    if (++opened == when.no_socket)
      return std::unexpected(io::error::no_descriptors);
    auto made = from.open();
    if (!made)
      return std::unexpected(made.error());
    return socket_type{std::move(*made), this, opened};
  }
  void take_all() {
    for (auto l = pool->try_acquire(); !l.empty(); l = pool->try_acquire())
      taken.push_back(std::move(l));
  }

  native from;
  buffer_pool* pool;
  const exec::executor* clock;
  shortage when{};
  unsigned opened = 0, sent = 0, refused = 0;
  std::vector<lease> taken{};
  fixed_buffer_pool<2048, 1> own{};
};
static_assert(dns::socket_source<short_sockets>);

// TCP connections of a host that runs short at one step of a truncated answer's retry.
struct short_streams {
  enum class step : std::uint8_t { connect_descriptors, connect_buffer, write, read };
  using endpoint_type = io::ipv4_endpoint;
  using done = io::testing::ready<io::completion<std::size_t>>;
  struct stream_type {
    short_streams* owner = nullptr;
    done write(vtr::lease buffer, io::cancel_token = {}, io::write_mode = io::write) {
      if (owner->at == step::write)
        return {{std::unexpected(io::error::no_buffer_space), std::move(buffer)}};
      const std::size_t size = buffer.size();
      return {{size, std::move(buffer)}};
    }
    done read(vtr::lease buffer, io::cancel_token = {}) {
      return {{std::unexpected(io::error::no_buffer_space), std::move(buffer)}};
    }
    io::result<void> shutdown_write() { return {}; }
    void close() noexcept {}
  };
  io::testing::ready<io::result<stream_type>> connect(endpoint_type, io::cancel_token) {
    ++connects;
    if (at == step::connect_descriptors)
      return {std::unexpected(io::error::no_descriptors)};
    if (at == step::connect_buffer)
      return {std::unexpected(io::error::no_buffer_space)};
    return {stream_type{this}};
  }
  step at;
  unsigned connects = 0;
};
static_assert(dns::stream_source<short_streams>);

// Host 1 asks hosts 2 and 3, two name servers that know www.test.
struct lab {
  using resolver_type = dns::resolver<short_sockets, exec::executor>;

  lab() {
    const std::array<io::ipv4_endpoint, 2> servers{{{addr(2), 0}, {addr(3), 0}}};
    resolver.set_servers(servers);
    for (std::size_t i = 0; i < 2; ++i) {
      scripts[i].hosts[0] = {"www.test", addr(80), 300};
      sim.ex.spawn(name_server(*hosts[i], scripts[i], stop.token()));
    }
  }
  ~lab() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  static task<void> name_server(net::stack& host, server_script& script, io::cancel_token stop) {
    fixed_buffer_pool<2048, 4> buffers;
    auto socket = host.udp_bind(dns::server_port);
    co_await dns::testing::serve(socket, buffers, script, stop);
  }
  static task<void> look(auto& asked, dns::result* out, io::cancel_token give_up) {
    *out = co_await asked.resolve("www.test", dns::type_a, give_up);
  }
  // Looks www.test up; `took` is how long that was.
  dns::result resolve(auto& asked, io::cancel_token give_up = {}) {
    dns::result out;
    const instant start = sim.ex.now();
    REQUIRE(sim.run(look(asked, &out, give_up), seconds(120)));
    took = sim.ex.now() - start;
    return out;
  }
  dns::result resolve() { return resolve(resolver); }

  net::testing::sim_network sim;
  net::stack& client = sim.add_host(1).net;
  std::array<net::stack*, 2> hosts{&sim.add_host(2).net, &sim.add_host(3).net};
  std::array<server_script, 2> scripts{};
  io::cancel_source stop;
  fixed_buffer_pool<2048, 4> pool;
  net::legacy::udp_socket_source native{net::udp_socket_source{&client}};
  short_sockets sockets{native, &pool, &sim.ex};
  dns::config cfg{.seed = random::key{7, 7}};
  resolver_type resolver{sockets, sim.ex, pool, cfg};
  duration took{};
};

} // namespace

TEST_CASE("dns exhaustion: with no buffer free a lookup ends at once with no_resources, and the "
          "next one works") {
  lab t;
  t.sockets.take_all();
  CHECK(t.resolve().code == dns::status::no_resources);
  CHECK_EQ(t.took.ns, 0);
  CHECK_EQ(t.resolver.stats().no_buffer, 1u);
  CHECK_EQ(t.sockets.sent, 0u);
  t.sockets.taken.clear();
  CHECK(t.resolve().code == dns::status::ok);
}

TEST_CASE("dns exhaustion: buffers that are gone once the query has left end the lookup at once, "
          "with no second server asked") {
  lab t;
  t.sockets.when.pool_empty_after = 1;
  CHECK(t.resolve().code == dns::status::no_resources);
  CHECK(t.took < milliseconds(10));
  CHECK_EQ(t.resolver.stats().no_buffer, 1u);
  CHECK_EQ(t.sockets.sent, 1u);
  CHECK_EQ(t.scripts[1].queries, 0u);
}

TEST_CASE("dns exhaustion: buffers that are gone when the second server is asked end the lookup "
          "then, after the first one's time alone") {
  lab t;
  t.scripts[0].mode = server_script::reply::silent;
  t.sockets.when.pool_empty_after = 2;
  CHECK(t.resolve().code == dns::status::no_resources);
  CHECK(t.took >= seconds(2));
  CHECK(t.took < milliseconds(2010));
  CHECK_EQ(t.sockets.opened, 2u);
}

TEST_CASE("dns exhaustion: a server that failed before does not hide a shortage") {
  lab t;
  t.scripts[0].mode = server_script::reply::server_failure;
  t.sockets.when.pool_empty_after = 2;
  CHECK(t.resolve().code == dns::status::no_resources);
}

TEST_CASE("dns exhaustion: a lone server is asked again from another socket when the first one "
          "broke, and not before its time") {
  lab t;
  const io::ipv4_endpoint first{addr(2), 0};
  t.resolver.set_servers({&first, 1});
  t.sockets.when.broken = 1;
  CHECK(t.resolve().code == dns::status::ok);
  CHECK(t.took >= seconds(2));
  CHECK(t.took < milliseconds(2010));
  CHECK_EQ(t.sockets.opened, 2u);
}

TEST_CASE("dns exhaustion: a query that the stack has no room for leaves when it has some, to the "
          "same server and within its time") {
  lab t;
  t.sockets.when.sends_refused_until = t.sim.ex.now() + milliseconds(5);
  CHECK(t.resolve().code == dns::status::ok);
  CHECK(t.took >= milliseconds(5));
  CHECK(t.took < milliseconds(10));
  CHECK_EQ(t.resolver.stats().no_buffer, 3u); // at 0, 1 and 3 ms
  CHECK_EQ(t.sockets.sent, 1u);
  CHECK_EQ(t.sockets.opened, 1u);
  CHECK_EQ(t.scripts[1].queries, 0u);
}

TEST_CASE("dns exhaustion: a stack that never has room for a query is as a silent server, and the "
          "next lookup works") {
  lab t;
  t.scripts[0].mode = t.scripts[1].mode = server_script::reply::silent;
  CHECK(t.resolve().code == dns::status::timed_out);
  const duration silent = t.took;
  t.resolver.flush();
  t.scripts[0].mode = t.scripts[1].mode = server_script::reply::answer;
  const auto sent = t.sockets.sent;
  t.sockets.when.sends_refused_until = instant::max();
  CHECK(t.resolve().code == dns::status::timed_out);
  CHECK(t.took >= silent - milliseconds(6 * 64)); // each question's last try may come a pause early
  CHECK(t.took <= silent);
  CHECK_EQ(t.sockets.sent, sent);
  CHECK(t.resolver.stats().no_buffer > 100u);
  CHECK(t.resolver.stats().no_buffer < 1000u); // it waits between two tries
  t.sockets.when.sends_refused_until = {};
  CHECK(t.resolve().code == dns::status::ok); // no server failed: nothing is remembered
  CHECK(t.took < milliseconds(10));
}

TEST_CASE("dns exhaustion: a lookup that waits for room ends when it is canceled") {
  lab t;
  t.sockets.when.sends_refused_until = instant::max();
  io::cancel_source give_up;
  t.sim.w.at(t.sim.ex.now() + milliseconds(40), [&] { give_up.request_cancel(); });
  CHECK(t.resolve(t.resolver, give_up.token()).code == dns::status::canceled);
  CHECK_EQ(t.took.ns, milliseconds(40).ns);
}

TEST_CASE("dns exhaustion: on a network card that is full for a moment a lookup gets its address") {
  lab t;
  CHECK(t.resolve().code == dns::status::ok); // it knows where the server is
  t.resolver.flush();
  net::testing::full_card card(t.client);
  t.sim.w.at(t.sim.ex.now() + milliseconds(5), [&] { card.places = 100; });
  CHECK(t.resolve().code == dns::status::ok);
  CHECK(card.refused > 0u);
  CHECK(t.took < milliseconds(10));
}

TEST_CASE(
    "dns exhaustion: a server that the stack can't ask for its address now is tried again for "
    "a moment, and then the next one is asked") {
  lab t;
  t.sockets.when.refusal = io::error::host_unreachable;
  t.sockets.when.sends_refused_until = t.sim.ex.now() + milliseconds(5);
  CHECK(t.resolve().code == dns::status::ok);
  CHECK(t.took < milliseconds(10));
  CHECK_EQ(t.scripts[0].queries, 1u); // the first one itself
  t.resolver.flush();
  t.sockets.when.sends_refused_until = t.sim.ex.now() + milliseconds(100);
  CHECK(t.resolve().code == dns::status::ok);
  CHECK(t.took < milliseconds(150));
  CHECK_EQ(t.scripts[0].queries, 1u);
  CHECK_EQ(t.scripts[1].queries, 1u);
}

TEST_CASE("dns exhaustion: a stack with no buffer for the answer ends the lookup at once") {
  lab t;
  t.sockets.when.receive_refused = 1;
  CHECK(t.resolve().code == dns::status::no_resources);
  CHECK(t.took < milliseconds(10));
  CHECK_EQ(t.resolver.stats().no_buffer, 1u);
  CHECK_EQ(t.sockets.opened, 1u);
}

TEST_CASE("dns exhaustion: with no socket a lookup ends at once with no_resources") {
  lab t;
  t.sockets.when.no_socket = 1;
  CHECK(t.resolve().code == dns::status::no_resources);
  CHECK_EQ(t.took.ns, 0);
  CHECK_EQ(t.resolver.stats().no_socket, 1u);
  CHECK_EQ(t.sockets.opened, 1u);
}

TEST_CASE("dns exhaustion: with no buffer free for the TCP retry the lookup ends at once, nothing "
          "connected") {
  lab t;
  t.scripts[0].mode = server_script::reply::truncated;
  t.sockets.when.pool_empty_at_answer = 1;
  short_streams streams{.at = short_streams::step::read};
  dns::resolver asked(t.sockets, streams, t.sim.ex, t.pool, t.cfg);
  const std::array<io::ipv4_endpoint, 2> servers{{{addr(2), 0}, {addr(3), 0}}};
  asked.set_servers(servers);
  CHECK(t.resolve(asked).code == dns::status::no_resources);
  CHECK(t.took < milliseconds(10));
  CHECK_EQ(asked.stats().no_buffer, 1u);
  CHECK_EQ(asked.tcp_stats().queries, 1u);
  CHECK_EQ(asked.tcp_stats().failures, 0u);
  CHECK_EQ(streams.connects, 0u);
}

TEST_CASE("dns exhaustion: a TCP retry that finds no socket or no buffer, at its connect, its "
          "write or its read, ends the lookup at once") {
  using step = short_streams::step;
  for (const step at : {step::connect_descriptors, step::connect_buffer, step::write, step::read}) {
    lab t;
    t.scripts[0].mode = server_script::reply::truncated;
    short_streams streams{.at = at};
    dns::resolver asked(t.native, streams, t.sim.ex, t.pool, t.cfg);
    const std::array<io::ipv4_endpoint, 2> servers{{{addr(2), 0}, {addr(3), 0}}};
    asked.set_servers(servers);
    CHECK(t.resolve(asked).code == dns::status::no_resources);
    CHECK(t.took < milliseconds(10));
    CHECK_EQ(streams.connects, 1u);
    CHECK_EQ(asked.stats().no_socket, at == step::connect_descriptors ? 1u : 0u);
    CHECK_EQ(asked.stats().no_buffer, at == step::connect_descriptors ? 0u : 1u);
    CHECK_EQ(asked.tcp_stats().failures, 0u);
    CHECK_EQ(t.scripts[1].queries, 0u);
  }
}

TEST_CASE("dns exhaustion: one free buffer is enough for a lookup") {
  lab t;
  t.sockets.take_all();
  t.sockets.taken.pop_back();
  CHECK(t.resolve().code == dns::status::ok);
  CHECK_EQ(t.resolver.stats().no_buffer, 0u);
}

TEST_CASE("dns: a resolver's types follow from what it is made with: sockets and timers, with "
          "frames of the caller's, with TCP") {
  lab t;
  using sockets = net::legacy::udp_socket_source;
  using streams = net::legacy::tcp_stream_source;
  using vtr::testing::counting_frames;
  const io::ipv4_endpoint server{addr(2), dns::server_port};

  dns::resolver plain(t.native, t.sim.ex, t.pool, {.seed = random::key{7, 7}});
  static_assert(std::is_same_v<decltype(plain), dns::resolver<sockets, exec::executor>>);
  plain.set_servers(std::span(&server, 1));
  CHECK(t.resolve(plain).code == dns::status::ok);

  counting_frames frames;
  dns::resolver counted(t.native, t.sim.ex, t.pool, {.seed = random::key{7, 7}}, frames);
  static_assert(std::is_same_v<decltype(counted),
                               dns::resolver<sockets, exec::executor, 8, counting_frames>>);
  counted.set_servers(std::span(&server, 1));
  CHECK(t.resolve(counted).code == dns::status::ok);

  streams connections(net::tcp_stream_source{&t.client});
  dns::resolver with_tcp(t.native, connections, t.sim.ex, t.pool, {.seed = random::key{7, 7}});
  static_assert(
      std::is_same_v<decltype(with_tcp),
                     dns::resolver<sockets, exec::executor, 8, alloc::default_pool, streams>>);
  with_tcp.set_servers(std::span(&server, 1));
  CHECK(t.resolve(with_tcp).code == dns::status::ok);
}
