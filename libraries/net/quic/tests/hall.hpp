// A server of many connections for tests of its driver: serve over an endpoint whose clients are
// driven by hand, on the simulator's datagram sockets and virtual time.
//
// With TURNS_TOGETHER (a definition of the test's target) its socket is one whose sends cost less
// together, so that the driver has several on their way, whose ends a test chooses (held_send).
// With TURNS_WITHOUT_BACKLOG it cannot hand out what waits, as an image's or Windows'.
#pragma once

#ifndef TURNS_WITHOUT_BACKLOG
#define TURNS_WITHOUT_BACKLOG 0
#endif

#ifndef TURNS_TOGETHER
#define TURNS_TOGETHER 0
#endif

#include <algorithm>
#include <array>
#include <coroutine>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/quic/adapter.hpp>

#include <vtr/quic/testing/fake_tls.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

namespace vtr::quic::testing {

using small_storage = connection_storage<6, 1024, 1024, 16>;
// For more than 64 datagrams on their way.
using large_storage = connection_storage<6, 131072, 1024, 128>;

// The simulator's socket, or a failure in its place.
template <class Make>
struct made_by { // so that an awaiter that cannot be moved is made where it stays
  Make make;
  operator std::invoke_result_t<Make&>() { return make(); }
};
template <class Result, class Awaiter>
struct may_fail {
  std::optional<Result> failure;
  std::optional<Awaiter> real;
  template <class Make>
  may_fail(std::optional<io::error> with, vtr::lease buffer, Make make) {
    if (with)
      failure.emplace(Result{std::unexpected(*with), std::move(buffer)});
    else
      real.emplace(made_by{[&] { return make(std::move(buffer)); }});
  }
  bool await_ready() noexcept { return failure || real->await_ready(); }
  template <class Promise>
  auto await_suspend(std::coroutine_handle<Promise> h) noexcept {
    return real->await_suspend(h);
  }
  Result await_resume() { return failure ? std::move(*failure) : real->await_resume(); }
};

struct failing_socket;
// A send whose end the test chooses while its socket is `holding`; else it ends at once.
struct held_send {
  failing_socket& on;
  vtr::lease buffer;
  io::ipv4_endpoint to;
  io::cancel_token stop; // when requested, the test ends it so or otherwise
  std::optional<io::error> failure{};
  bool throws = false;
  std::coroutine_handle<> waiter{};
  held_send(failing_socket& socket, vtr::lease out, io::ipv4_endpoint where, io::cancel_token ends)
      : on(socket), buffer(std::move(out)), to(where), stop(ends) {}
  held_send(const held_send&) = delete;
  held_send& operator=(const held_send&) = delete;
  ~held_send();
  [[nodiscard]] bool await_ready() const noexcept;
  void await_suspend(std::coroutine_handle<> h) noexcept;
  io::completion<std::size_t> await_resume();
};

// What held sends need of their socket.
struct held_sends {
  bool holding = false;
  std::vector<held_send*> held;    // on their way, the oldest first
  std::vector<vtr::lease> with_it; // of sends that were abandoned: the system still has them
  buffer_pool* passing = nullptr;  // what goes on to the network lies there
  // The one at `at` ends, well or so.
  void end(std::size_t at, std::optional<io::error> failure = {}, bool throws = false) {
    held_send* const which = held.at(at);
    held.erase(held.begin() + static_cast<std::ptrdiff_t>(at));
    which->failure = failure;
    which->throws = throws;
    std::exchange(which->waiter, {}).resume();
  }
};

struct failing_socket {
  using real_socket = sim::legacy::datagram_socket;
  using endpoint_type = io::ipv4_endpoint;
  template <class Awaiter>
  using or_failure = may_fail<io::await_result_t<Awaiter>, Awaiter>;
  static constexpr bool sends_together = TURNS_TOGETHER != 0;

  real_socket real;
  std::uint16_t bad_port = 0;           // sends to it fail
  std::optional<io::error> receiving{}; // each receive fails so, `failures` times
  int failures = 0;
  std::optional<io::error> sending = io::error::network_unreachable;
  unsigned receives = 0;
  held_sends sends{};
  bool room = true; // on its network card
  [[nodiscard]] bool room_to_send() const noexcept { return room; }

  auto receive_from(vtr::lease buffer, io::cancel_token stop = {}) {
    ++receives;
    const bool fails = receiving && failures > 0;
    failures -= fails;
    return or_failure<decltype(real.receive_from(std::move(buffer), stop))>(
        fails ? receiving : std::nullopt, std::move(buffer),
        [this, stop](vtr::lease&& in) { return real.receive_from(std::move(in), stop); });
  }
  auto send_to(vtr::lease buffer, io::ipv4_endpoint to, io::cancel_token stop = {}) {
    if constexpr (sends_together)
      return held_send(*this, std::move(buffer), to, stop);
    else
      return or_failure<decltype(real.send_to(std::move(buffer), to, stop))>(
          to.port() == bad_port ? sending : std::nullopt, std::move(buffer),
          [this, to, stop](vtr::lease&& out) { return real.send_to(std::move(out), to, stop); });
  }
  static task<void> pass(failing_socket& on, vtr::lease out, io::ipv4_endpoint to) {
    (void)co_await on.real.send_to(std::move(out), to);
  }
  unsigned looks = 0; // of receive_waiting
#if !TURNS_WITHOUT_BACKLOG
  std::size_t receive_waiting(std::span<io::waiting_datagram<endpoint_type>> into) noexcept {
    ++looks;
    return real.receive_waiting(into);
  }
#endif
  void set_ttl(std::uint8_t) {}
  bool never_fragment() noexcept { return true; } // the simulator's network cuts nothing
  [[nodiscard]] io::ipv4_endpoint local_endpoint() const noexcept { return real.local_endpoint(); }
};

inline held_send::~held_send() {
  if (!waiter)
    return;
  on.sends.held.erase(std::find(on.sends.held.begin(), on.sends.held.end(), this));
  on.sends.with_it.push_back(std::move(buffer));
}
inline bool held_send::await_ready() const noexcept { return !on.sends.holding; }
inline void held_send::await_suspend(std::coroutine_handle<> h) noexcept {
  waiter = h;
  on.sends.held.push_back(this);
}
inline io::completion<std::size_t> held_send::await_resume() {
  if (throws)
    io::raise_failure(failure.value_or(io::error::closed));
  if (!failure && to.port() == on.bad_port)
    failure = on.sending;
  if (failure)
    return {std::unexpected(*failure), std::move(buffer)};
  const std::size_t size = buffer.size();
  vtr::lease copy = on.sends.passing->try_acquire();
  REQUIRE(!copy.empty());
  std::copy(buffer.bytes().begin(), buffer.bytes().end(), copy.append(size).begin());
  REQUIRE(start_detached(failing_socket::pass(on, std::move(copy), to)));
  return {size, std::move(buffer)};
}
static_assert(io::together_datagram_socket<failing_socket> == (TURNS_TOGETHER != 0));

// Can be told to have no memory for a coroutine.
struct scarce_frames {
  bool none = false;
  unsigned given = 0;
  void* allocate(std::size_t size, std::size_t alignment) noexcept {
    given += !none;
    return none ? nullptr : alloc::default_pool::allocate(size, alignment);
  }
  void deallocate(void* at, std::size_t size, std::size_t alignment) noexcept {
    alloc::default_pool::deallocate(at, size, alignment);
  }
};
using driver_t = driver<failing_socket, exec::executor, scarce_frames>;

// A client and the server's connection of its slot.
struct guest {
  std::uint16_t port = 50000;
  explicit guest(bool large = false)
      : more(large ? std::make_unique<std::array<large_storage, 2>>() : nullptr) {}
  small_storage server_memory, client_memory;
  std::unique_ptr<std::array<large_storage, 2>> more;
  connection server{more ? (*more)[0].memory() : server_memory.memory()},
      client{more ? (*more)[1].memory() : client_memory.memory()};
  fake_tls server_tls{{.side = role::server, .seed = 9}}, client_tls{{.seed = 3}};
};

// What a turn does, and a list of whose turns there were.
struct turn_log {
  std::function<void(connection&)> on_turn;
  std::vector<const connection*> turns;
  std::vector<const connection*> told, missed_some; // by `sent` and `missed`
  std::function<void()> on_told;                    // at each `sent`
  unsigned all_ended = 0;                           // calls of all_sent
  void all_sent() noexcept { ++all_ended; }
  void sent(connection& c) noexcept {
    told.push_back(&c);
    if (on_told)
      on_told();
  }
  void missed(connection& c) noexcept { missed_some.push_back(&c); }
  void operator()(connection& c) {
    event e;
    while (c.poll_event(e)) {
    }
    turns.push_back(&c);
    if (on_turn)
      on_turn(c);
  }
  [[nodiscard]] std::size_t of(const connection& c) const {
    return static_cast<std::size_t>(std::count(turns.begin(), turns.end(), &c));
  }
};

// A server with `count` connections that are established and quiet, all from one address, but
// for the first `lost` of them, which have a port that nothing can be sent to.
struct hall {
  static constexpr std::uint16_t lost_port = 50001;
  explicit hall(std::size_t count, bool large = false, std::size_t lost = 0) {
    for (std::size_t i = 0; i < count; ++i) {
      guests.push_back(std::make_unique<guest>(large));
      if (i < lost)
        guests.back()->port = lost_port;
      slots.push_back(&guests.back()->server);
    }
    ep.emplace(endpoint_config{.connection = cfg, .tls = {this, &session_of}},
               std::span<connection* const>(slots));
    server_socket.emplace(
        failing_socket{.real = std::move(*sim::legacy::datagram_socket::bind(net, server_at)),
                       .bad_port = lost_port});
    server_socket->sends.passing = &client_pool;
    client_socket.emplace(*sim::legacy::datagram_socket::bind(net, client_at));
    for (const auto& g : guests)
      REQUIRE(g->client.connect(cfg, g->client_tls, to_path(server_at), world.now()));
    for (int round = 0; round < 6; ++round) { // the last ones for delayed ACKs
      for (const auto& g : guests)
        talk(*g);
      world.wait(world.now() + time::milliseconds(30));
      for (const auto& g : guests) {
        g->client.on_timeout(world.now());
        g->server.on_timeout(world.now());
      }
    }
    for (const auto& g : guests)
      REQUIRE(g->server.handshake_confirmed() && g->client.handshake_confirmed());
    serving.emplace(*server_socket, ex, pool, stats, frames);
  }
  ~hall() {
    stop.request_cancel();
    server_socket->sends.holding = false;
    while (!server_socket->sends.held.empty())
      server_socket->sends.end(0);
    (void)run_until([this] { return ex.stats().live_tasks == 0; }, time::seconds(5));
  }
  hall(const hall&) = delete;
  hall& operator=(const hall&) = delete;

  static tls_session* session_of(void* self, std::size_t slot) noexcept {
    guest& g = *static_cast<hall*>(self)->guests[slot];
    g.server_tls = fake_tls({.side = role::server, .seed = 9});
    return &g.server_tls;
  }

  // Without the socket, which serve may not have yet: all that both have to say now.
  void talk(guest& g) {
    std::array<std::byte, 1500> d{}, reply{};
    for (bool any = true; any;) {
      any = false;
      for (std::size_t n = 0; (n = g.client.send(d, world.now()).size) != 0; any = true)
        (void)ep->receive(std::span(d).first(n),
                          to_path(io::ipv4_endpoint{client_at.address(), g.port}), world.now(),
                          reply);
      for (std::size_t n = 0; (n = g.server.send(d, world.now()).size) != 0; any = true)
        g.client.receive(std::span(d).first(n), to_path(server_at), 0, world.now());
    }
  }

  // One byte on a new stream of the client's, sent through the socket.
  void say(guest& g) {
    const auto id = g.client.open_stream(stream_kind::uni);
    REQUIRE(id.has_value());
    const std::array byte{std::byte{1}};
    REQUIRE(g.client.write(*id, byte, io::flush).has_value());
    post(g.client);
  }
  // The same in the middle of a turn, without the executor, which would send it after that.
  void say_at_once(guest& g) {
    const auto id = g.client.open_stream(stream_kind::uni);
    REQUIRE(id.has_value());
    const std::array byte{std::byte{1}};
    REQUIRE(g.client.write(*id, byte, io::flush).has_value());
    std::array<std::byte, 1500> d{};
    const std::size_t n = g.client.send(d, world.now()).size;
    start_detached(send(*this, {d.begin(), d.begin() + static_cast<std::ptrdiff_t>(n)}));
  }
  void post(connection& client) {
    std::array<std::byte, 1500> d{};
    for (std::size_t n = 0; (n = client.send(d, world.now()).size) != 0;)
      REQUIRE(ex.spawn(send(*this, {d.begin(), d.begin() + static_cast<std::ptrdiff_t>(n)})));
  }
  static task<void> send(hall& h, std::vector<std::byte> bytes) {
    vtr::lease out = h.client_pool.try_acquire();
    REQUIRE(!out.empty());
    std::copy(bytes.begin(), bytes.end(), out.append(bytes.size()).begin());
    (void)co_await h.client_socket->send_to(std::move(out), h.server_at);
  }
  // Bytes that the server has for the client, written outside a turn.
  static void write_to(guest& g) {
    const auto id = g.server.open_stream(stream_kind::uni);
    REQUIRE(id.has_value());
    const std::array byte{std::byte{2}};
    REQUIRE(g.server.write(*id, byte, io::flush).has_value());
  }

  static task<void> serve(hall& h) {
    co_await h.serving->serve(*h.ep, h.log, h.stop.token());
    h.ended = true;
  }
  // Serves, and lets the turns of the beginning pass.
  void begin() {
    REQUIRE(ex.spawn(serve(*this)));
    run(time::milliseconds(1));
    REQUIRE(log.turns.size() == guests.size());
    REQUIRE(ep->consistent(true));
    log.turns.clear();
  }

  template <class Done>
  bool run_until(Done&& done, time::duration limit) {
    const auto end = world.now() + limit;
    while (!done()) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= world.poll();
      if (progress)
        continue;
      const auto next = std::min(ex.next_timer(), world.next_event());
      if (next == time::instant::max() || next > end) {
        world.wait(end);
        return false;
      }
      world.wait(next);
    }
    return true;
  }
  // In a turn: it takes so long. What is on its way arrives meanwhile.
  void work(time::duration t) {
    for (const auto end = world.now() + t; world.now() < end;)
      world.wait(end);
  }
  void run(time::duration t) {
    (void)run_until([] { return false; }, t);
  }

  sim::world world{5};
  sim::io_backend backend{world};
  // Without latency: time stands still while there are turns, so nothing else would arrive.
  sim::datagram_network net{backend, sim::datagram_config{.latency = time::duration::zero()}};
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  fixed_buffer_pool<2048, 8> pool;
  fixed_buffer_pool<2048, 256> client_pool;
  random::seeded_source entropy{5};
  std::array<std::byte, 32> key{std::byte{7}};
  config cfg{.entropy = random::entropy_ref(entropy),
             .static_key = key,
             .max_streams_bidi = 1,
             .max_streams_uni = 2};
  const io::ipv4_endpoint server_at{io::ipv4_address::from_octets(10, 0, 0, 1), 443};
  const io::ipv4_endpoint client_at{io::ipv4_address::from_octets(10, 0, 0, 2), 50000};
  std::vector<std::unique_ptr<guest>> guests;
  std::vector<connection*> slots;
  std::optional<endpoint> ep;
  std::optional<failing_socket> server_socket;
  std::optional<sim::legacy::datagram_socket> client_socket;
  driver_stats stats;
  scarce_frames frames;
  std::optional<driver_t> serving;
  turn_log log;
  io::cancel_source stop;
  bool ended = false;
};

// A coroutine whose frame the test destroys when it likes.
struct by_hand {
  struct promise_type : vtr::async_frame {
    std::exception_ptr failed;
    by_hand get_return_object() {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() noexcept { failed = std::current_exception(); }
  };
  std::coroutine_handle<promise_type> frame;
};
inline by_hand serve_by_hand(hall& in) {
  co_await in.serving->serve(*in.ep, in.log, in.stop.token());
}

} // namespace vtr::quic::testing
