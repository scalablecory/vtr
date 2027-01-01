// Real streams below the twins of rooms_twin.hpp: the native TCP stack, whose `write_owned` keeps a
// buffer until the client has acknowledged it, and TLS, whose write() is a coroutine with a frame
// of its own. As `Below` of over_http1_of.
#pragma once

#include "http_fixture.hpp"
#include <cstddef>
#include <cstdint>
#include <list>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls/testing/secure_peer.hpp>
#include <vtr/tls/testing/test_credentials.hpp>
#include <vtr/tls_stream/stream.hpp>

namespace {

// Two hosts on one wire.
struct native_below {
  struct world : net::testing::sim_network {
    world() : basic_sim_network(7, {.latency = milliseconds(2)}) {
      add_host(1);
      add_host(2);
    }
  };
  using client = io::legacy_stream<net::tcp_stream>;
  using server = client;
  // An acknowledgment may come this much later.
  static constexpr duration settles = milliseconds(200);
  // Of a request, so that it never shuts the server's window: behind a shut one the stack is slow
  // to hear what the client has acknowledged, and an answer waits for that.
  static constexpr std::size_t most_body = 2000;
  std::uint16_t port = 7000;

  static task<void> accept(net::tcp_listener& at, net::tcp_stream* out) {
    auto got = co_await at.accept();
    VTR_ASSERT(got.has_value());
    *out = std::move(*got);
  }
  static task<void> dial(net::stack& from, io::ipv4_endpoint to, net::tcp_stream* out) {
    auto got = co_await from.tcp_connect(to);
    VTR_ASSERT(got.has_value());
    *out = std::move(*got);
  }
  std::pair<client, server> pair(auto& f, const sim::stream_config&) {
    auto listener = f.hosts[1]->net.tcp_listen(++port);
    net::tcp_stream near, far;
    VTR_ASSERT(f.run(
        both(accept(listener, &far), dial(f.hosts[0]->net, {net::testing::addr(2), port}, &near))));
    return {std::move(near), std::move(far)};
  }
  static task<void> both(task<void> one, task<void> other) {
    co_await vtr::when_all(std::move(one), std::move(other));
  }
  void end(auto&) {}
};

// The client's frames, which no refusal of a test is meant for.
struct own_frames {
  static constexpr std::align_val_t aligned{64}; // as far as a frame asks
  void* allocate(std::size_t size, std::size_t) noexcept {
    return ::operator new(size, aligned, std::nothrow);
  }
  void deallocate(void* frame, std::size_t, std::size_t) noexcept {
    ::operator delete(frame, aligned);
  }
};
inline constinit own_frames clients_frames{};

// TLS over the simulated streams.
struct secure_below {
  using world = simulated_world;
  using provider = tls::default_provider;
  using trust = tls::x509_authenticator<provider::schemes>;
  using client_end = tls::client<provider, trust>;
  using client_state = tls::stream_state<client_end, sim::stream, own_frames>;
  using peer = tls::testing::secure_peer<sim::stream>;
  using client = io::legacy_stream<tls::stream<client_end, sim::stream, own_frames>>;
  using server = io::legacy_stream<std::remove_cvref_t<decltype(std::declval<peer&>().stream())>>;
  static constexpr duration settles{};
  static constexpr std::size_t most_body = 40'000;

  struct side {
    side(secure_below& of, sim::stream below)
        : end({.random = of.chance,
               .clock = tls::clock_ref(of.theirs.clock),
               .authenticator = of.believes,
               .server_name = "server.test"},
              std::span(room).first(16384)),
          state(end, std::move(below),
                {.in = std::span(room).subspan(16384, tls::max_record),
                 .out = std::span(room).subspan(16384 + tls::max_record, 2 * tls::max_record),
                 .plain = std::span(room).subspan(16384 + 3 * tls::max_record)},
                clients_frames) {}
    std::vector<std::byte> room = std::vector<std::byte>(16384 + 3 * tls::max_record + 4096);
    client_end end;
    client_state state;
  };
  struct chances { // what secure_peer asks a network for
    random::seeded_source source{12};
    random::seeded_source& entropy() { return source; }
  };

  tls::testing::test_credentials theirs;
  trust believes{theirs.authorities()};
  random::seeded_source source{11};
  crypto::hmac_drbg chance =
      *crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(source)});
  chances theirs_too;
  std::list<side> clients;
  std::list<peer> servers;

  static task<void> greets(side& one, peer& other) {
    co_await vtr::when_all(hears(one), answers(other));
  }
  static task<void> hears(side& one) {
    const bool secure = co_await one.state.handshake();
    VTR_ASSERT(secure);
  }
  static task<void> answers(peer& one) {
    const bool secure = co_await one.greet();
    VTR_ASSERT(secure);
  }
  std::pair<client, server> pair(auto& f, const sim::stream_config& pipe) {
    auto [near, far] = sim::make_stream_pair(f.b, pipe);
    side& one = clients.emplace_back(*this, std::move(near));
    peer& other = servers.emplace_back(theirs_too, std::move(far), theirs.who());
    VTR_ASSERT(f.run(greets(one, other)));
    return {client(one.state.handle()), server(std::move(other.stream()))};
  }
  static task<void> quiet(secure_below& of) {
    for (side& each : of.clients) {
      each.state.close();
      co_await each.state.quiesce();
    }
    for (peer& each : of.servers)
      co_await each.quiet();
  }
  // Before the states and their buffers go.
  void end(auto& f) { VTR_ASSERT(f.run(quiet(*this))); }
};

} // namespace
