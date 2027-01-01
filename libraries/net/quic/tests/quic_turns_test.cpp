// Who has a turn at a server of many connections, and when: the driver's serve over an endpoint
// whose clients are driven by hand here, on the simulator's datagram sockets and virtual time.
#include <algorithm>
#include <coroutine>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/quic/adapter.hpp>

#include <vtr/quic/testing/fake_tls.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;

namespace {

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
struct failing_socket {
  using real_socket = sim::legacy::datagram_socket;
  using endpoint_type = io::ipv4_endpoint;
  template <class Awaiter>
  using or_failure = may_fail<io::await_result_t<Awaiter>, Awaiter>;

  real_socket real;
  std::uint16_t bad_port = 0;           // sends to it fail
  std::optional<io::error> receiving{}; // each receive fails so, `failures` times
  int failures = 0;
  std::optional<io::error> sending = io::error::network_unreachable;
  unsigned receives = 0;
  bool room = true;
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
    return or_failure<decltype(real.send_to(std::move(buffer), to, stop))>(
        to.port() == bad_port ? sending : std::nullopt, std::move(buffer),
        [this, to, stop](vtr::lease&& out) { return real.send_to(std::move(out), to, stop); });
  }
  unsigned looks = 0; // of receive_waiting
  std::size_t receive_waiting(std::span<io::waiting_datagram<endpoint_type>> into) noexcept {
    ++looks;
    return real.receive_waiting(into);
  }
  void set_ttl(std::uint8_t) {}
  [[nodiscard]] io::ipv4_endpoint local_endpoint() const noexcept { return real.local_endpoint(); }
};
using driver_t = driver<failing_socket, exec::executor>;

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
    serving.emplace(*server_socket, ex, pool, stats);
  }
  ~hall() {
    stop.request_cancel();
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
  std::optional<driver_t> serving;
  turn_log log;
  io::cancel_source stop;
  bool ended = false;
};

} // namespace

TEST_CASE("quic turns: a datagram, a due timer and a wake give a turn to their connection and to "
          "no other") {
  hall h(100);
  h.begin();
  guest& spoken = *h.guests[41];
  h.say(spoken);
  h.run(time::milliseconds(5));
  CHECK_EQ(h.log.turns.size(), 1u);
  CHECK_EQ(h.log.of(spoken.server), 1u);
  // Its delayed ACK is the next thing that is due.
  h.run(time::milliseconds(25));
  CHECK_EQ(h.log.turns.size(), 2u);
  CHECK_EQ(h.log.of(spoken.server), 2u);

  guest& woken = *h.guests[73];
  h.serving->wake(woken.server);
  h.run(time::milliseconds(5));
  CHECK_EQ(h.log.turns.size(), 3u);
  CHECK_EQ(h.log.of(woken.server), 1u);
  h.serving->wake();
  h.run(time::milliseconds(5));
  CHECK_EQ(h.log.turns.size(), 103u);
  CHECK(h.ep->consistent(true));
}

TEST_CASE("quic turns: what is written outside a turn goes out at once with a wake, and not "
          "before") {
  hall h(10);
  h.begin();
  guest& g = *h.guests[3];
  const std::uint64_t before = g.server.statistics().datagrams_sent;
  hall::write_to(g);
  h.run(time::milliseconds(100));
  CHECK_EQ(g.server.statistics().datagrams_sent, before);
  h.serving->wake(g.server);
  h.run(time::milliseconds(1));
  CHECK_EQ(g.server.statistics().datagrams_sent, before + 1);
}

TEST_CASE("quic turns: a wake for a connection that has ended gives none, and once its slot has a "
          "new client, that one a needless one") {
  hall h(3);
  h.begin();
  guest& g = *h.guests[1];
  g.client.close(0);
  h.post(g.client);
  h.run(time::seconds(3)); // draining, then closed
  REQUIRE(g.server.state() == conn_state::closed);
  h.log.turns.clear();
  h.serving->wake(g.server);
  h.run(time::milliseconds(5));
  CHECK_EQ(h.log.turns.size(), 0u);
  CHECK(h.ep->consistent(true));

  guest next; // of its client only
  REQUIRE(next.client.connect(h.cfg, next.client_tls, to_path(h.server_at), h.world.now()));
  h.post(next.client);
  h.run(time::milliseconds(1));
  REQUIRE(g.server.state() == conn_state::handshaking);
  h.log.turns.clear();
  h.serving->wake(g.server);
  h.run(time::milliseconds(1));
  CHECK_EQ(h.log.turns.size(), 1u);
  CHECK_EQ(h.log.of(g.server), 1u);
  CHECK(h.ep->consistent(true));
}

TEST_CASE("quic turns: a connection that is reset or destroyed while its turn waits has none") {
  hall h(4);
  h.ep->ready(h.guests[0]->server);
  h.ep->ready(h.guests[1]->server);
  h.ep->ready(h.guests[2]->server);
  h.ep->settle(h.guests[1]->server); // timed as well
  h.guests[0]->server.reset();
  CHECK(h.ep->consistent());
  h.guests[1].reset();
  CHECK(h.ep->next_turn(h.world.now()) == &h.guests[2]->server);
  CHECK(h.ep->next_turn(h.world.now()) == nullptr);
  CHECK(h.ep->next_turn(time::instant::max()) == nullptr);
}

TEST_CASE("quic turns: a connection that ends in a turn it was woken for leaves no timer behind") {
  hall h(2);
  connection& c = h.guests[0]->server;
  c.close(1);
  std::array<std::byte, 1500> d{};
  REQUIRE(c.send(d, h.world.now()).size != 0);
  h.ep->settle(c);
  h.world.wait(c.next_timeout()); // its closing period is over
  h.ep->ready(c);
  REQUIRE(h.ep->next_turn(h.world.now()) == &c);
  c.on_timeout(h.world.now());
  REQUIRE(c.state() == conn_state::closed);
  CHECK(h.ep->consistent());
  CHECK(h.ep->next_turn(time::instant::max()) == nullptr);
}

TEST_CASE("quic turns: while many timers are due the socket is looked at, and a stop is heard") {
  constexpr std::size_t many = 400;
  hall h(many);
  h.begin();
  // All have a delayed ACK due at one moment.
  for (const auto& g : h.guests) {
    const auto id = g->client.open_stream(stream_kind::uni);
    REQUIRE(id.has_value());
    const std::array byte{std::byte{1}};
    REQUIRE(g->client.write(*id, byte, io::flush).has_value());
    std::array<std::byte, 1500> d{}, reply{};
    const std::size_t size = g->client.send(d, h.world.now()).size;
    REQUIRE(size != 0);
    (void)h.ep->receive(std::span(d).first(size), to_path(h.client_at), h.world.now(), reply);
    h.ep->settle(g->server);
  }
  h.serving->wake(h.guests[0]->server); // so that serve sees these timers
  h.run(time::milliseconds(5));
  h.log.turns.clear();
  const std::uint64_t before = h.ep->statistics().routed;
  std::size_t heard_after = 0;
  h.log.on_turn = [&](connection&) {
    if (h.log.turns.size() == 1)
      h.say(*h.guests[7]);
    if (heard_after == 0 && h.ep->statistics().routed != before)
      heard_after = h.log.turns.size();
    if (h.log.turns.size() == 300)
      h.stop.request_cancel();
  };
  h.run(time::milliseconds(30));
  CHECK(heard_after > driver_t::turns_between_looks); // the flood was there
  CHECK(heard_after <= 3 * driver_t::turns_between_looks);
  CHECK_EQ(h.log.turns.size(), 300u);
  CHECK(h.ended);
}

TEST_CASE("quic turns: while datagrams keep coming and all have a turn due, two go on for each "
          "datagram") {
  constexpr std::size_t many = 400;
  hall h(many);
  h.begin();
  const std::uint64_t before = h.ep->statistics().routed;
  std::vector<bool> had(many);
  std::size_t waiting = many, posted = 0;
  std::uint64_t came = 0;
  h.log.on_turn = [&](connection& c) {
    const auto at =
        static_cast<std::size_t>(std::find(h.slots.begin(), h.slots.end(), &c) - h.slots.begin());
    waiting -= !had[at];
    had[at] = true;
    const std::uint64_t routed = h.ep->statistics().routed - before;
    if (waiting == 0 && came == 0)
      came = routed;
    // There are always three more on their way, for those that are last in line.
    while (waiting != 0 && posted < routed + 3 && posted < many)
      h.say(*h.guests[many - ++posted]);
  };
  h.serving->wake();
  h.run(time::milliseconds(5));
  CHECK_EQ(waiting, 0u);
  CHECK(came > many / 4); // not one datagram in 64 turns
  CHECK(came < many * 5 / 8);
}

namespace {
// A crowd says one thing each while the server is in a turn that takes 1 ms, and each turn after
// it takes 20 us.
struct crowd {
  static constexpr std::size_t many = 200;
  static constexpr std::size_t late = 50; // of them, who say it later or not at all
  hall in{many + 1};
  bool came = false;
  crowd() {
    in.begin();
    in.log.on_turn = [this](connection& c) {
      if (came || &c != &in.guests[many]->server)
        return in.work(time::microseconds(20));
      came = true;
      for (std::size_t i = 0; i < many - late; ++i)
        in.say_at_once(*in.guests[i]);
      in.work(time::milliseconds(1));
    };
    in.serving->wake(in.guests[many]->server);
  }
};
} // namespace

TEST_CASE(
    "quic turns: what came while the server worked is out of the socket at the next look, and "
    "is served in its order") {
  crowd c;
  std::vector<const connection*> in_order;
  for (std::size_t i = 0; i < crowd::many; ++i)
    in_order.push_back(&c.in.guests[i]->server);
  const std::uint64_t before = c.in.stats.datagrams_in;
  const std::uint64_t routed = c.in.ep->statistics().routed;
  std::uint64_t taken_by_second = 0; // turn
  std::size_t next = crowd::many - crowd::late;
  const auto work = c.in.log.on_turn;
  c.in.log.on_turn = [&](connection& which) {
    if (c.in.log.turns.size() == 2)
      taken_by_second = c.in.stats.datagrams_in - before;
    // The late ones speak while the others are served, one in each turn.
    if (c.in.log.turns.size() > 1 && next < crowd::many)
      c.in.say_at_once(*c.in.guests[next++]);
    work(which);
  };
  c.in.run(time::milliseconds(20));
  CHECK_EQ(taken_by_second, crowd::many - crowd::late);
  std::vector<const connection*> firsts;
  for (const connection* const turn : c.in.log.turns)
    if (turn != &c.in.guests[crowd::many]->server &&
        std::find(firsts.begin(), firsts.end(), turn) == firsts.end())
      firsts.push_back(turn);
  CHECK(firsts == in_order);
  CHECK_EQ(c.in.stats.datagrams_in - before, crowd::many);
  CHECK_EQ(c.in.ep->statistics().routed - routed, crowd::many);
  CHECK_EQ(c.in.stats.no_buffer, 0u);
  CHECK(c.in.ep->consistent(true));
}

TEST_CASE("quic turns: other tasks run while a crowd is served from memory") {
  crowd c;
  std::vector<std::size_t> had; // turns that there were when the other task ran
  const auto other = [](hall& in, std::vector<std::size_t>& at) -> task<void> {
    while (at.size() < 30) {
      (void)co_await in.ex.sleep_until(in.ex.now() + time::microseconds(1), {});
      at.push_back(in.log.turns.size());
    }
  };
  REQUIRE(c.in.ex.spawn(other(c.in, had)));
  c.in.run(time::milliseconds(30));
  std::size_t before = 0;
  for (const std::size_t turns : had) {
    CHECK(turns - before <= 2 * driver_t::turns_after_datagram * 16); // 16 come in a row
    before = turns;
  }
  CHECK(before >= crowd::many - crowd::late);
}

TEST_CASE("quic turns: a crowd that finds no buffer is kept, and served when there are some") {
  crowd c;
  std::vector<vtr::lease> taken;
  const auto work = c.in.log.on_turn;
  bool scarce = true;
  c.in.log.on_turn = [&](connection& which) {
    work(which);
    while (scarce) {
      vtr::lease next = c.in.pool.try_acquire();
      if (next.empty())
        break;
      taken.push_back(std::move(next));
    }
  };
  const unsigned before = c.in.server_socket->receives;
  c.in.run(time::milliseconds(20));
  CHECK(c.in.log.turns.size() < 30);
  CHECK(c.in.server_socket->receives - before < 60); // no spin
  scarce = false;
  taken.clear();
  c.in.run(time::milliseconds(20));
  std::size_t heard = 0;
  for (std::size_t i = 0; i < crowd::many; ++i)
    heard += c.in.log.of(c.in.guests[i]->server) != 0;
  CHECK_EQ(heard, crowd::many - crowd::late);
}

namespace {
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
by_hand serve_by_hand(hall& in) { co_await in.serving->serve(*in.ep, in.log, in.stop.token()); }

// A server ends four times while it waits: for a datagram, for time or for a buffer, now and
// then woken a moment before. After each, wake() finds nobody; the last one serves.
void ends_while_it_waits(sim::trial& t) {
  auto& dice = t.dice();
  const auto some = [&dice](std::uint64_t below) {
    return time::microseconds(static_cast<std::int64_t>(dice.below(below)));
  };
  hall in(6);
  std::vector<vtr::lease> hoard;
  in.log.on_turn = [&](connection&) { in.work(some(90)); };
  in.server_socket->receiving = io::error::no_buffer_space;
  const auto ask = [&](guest& who) {
    (void)who.client.ping();
    in.post(who.client);
  };
  for (int life = 0; life < 4; ++life) {
    in.server_socket->failures = dice.chance(0.3) ? static_cast<int>(dice.below(5)) : 0;
    if (dice.chance(0.25))
      for (vtr::lease next; !(next = in.pool.try_acquire()).empty();)
        hoard.push_back(std::move(next));
    const by_hand one = serve_by_hand(in);
    for (std::uint64_t i = dice.below(6); i > 0; --i) {
      ask(*in.guests[dice.below(in.guests.size())]);
      if (dice.chance(0.5))
        in.serving->wake(in.guests[dice.below(in.guests.size())]->server);
      in.run(some(300));
    }
    t.must(!one.frame.done(), "it waits");
    if (dice.chance(0.5))
      in.serving->wake(); // it has not run on yet
    one.frame.destroy();
    in.serving->wake();
    in.serving->wake(in.guests[0]->server);
    in.run(some(300));
    hoard.clear();
  }
  in.server_socket->failures = 0;
  const by_hand last = serve_by_hand(in);
  in.run(time::milliseconds(50));
  in.log.turns.clear();
  ask(*in.guests[3]);
  in.run(time::milliseconds(40));
  t.must(in.log.of(in.guests[3]->server) >= 1, "the next one serves");
  t.must(in.ep->consistent(true), "the endpoint's lists say what the connections do");
  last.frame.destroy();
  in.run(time::milliseconds(1)); // the simulator gives the buffers back
}
} // namespace

TEST_CASE("quic turns: a server that is destroyed while it waits leaves nothing behind, and "
          "another one goes on with its endpoint") {
  CHECK(sim::search(100, ends_while_it_waits));
}

TEST_CASE("quic turns: a server that waits, or has little to do, never looks for a crowd") {
  hall h(10);
  h.begin();
  h.log.on_turn = [&](connection&) { h.work(time::microseconds(20)); };
  const unsigned before = h.server_socket->looks;
  const unsigned receives = h.server_socket->receives;
  for (int i = 0; i < 10; ++i) {
    h.say(*h.guests[static_cast<std::size_t>(i)]);
    h.run(time::milliseconds(1));
  }
  h.run(time::seconds(1));
  CHECK_EQ(h.server_socket->looks, before);
  CHECK(h.server_socket->receives - receives < 60);
}

TEST_CASE("quic turns: ready ones and due ones go by turns, each in their order, and a datagram's "
          "connection before them") {
  hall h(6);
  const auto of = [&](std::size_t i) { return &h.guests[i]->server; };
  h.ep->ready(*of(0));
  h.ep->ready(*of(1));
  h.ep->ready(*of(2));
  h.ep->settle(*of(3)); // the idle timeouts
  h.ep->settle(*of(4));
  constexpr time::instant late = time::instant::max();
  CHECK(h.ep->next_turn(late) == of(0));
  const connection* const due = h.ep->next_turn(late);
  CHECK((due == of(3) || due == of(4)));
  h.ep->ready_first(*of(5));
  h.ep->ready_first(*of(2)); // it waits already
  CHECK(h.ep->next_turn(late) == of(2));
  CHECK(h.ep->next_turn(late) == of(5));
  const connection* const other = h.ep->next_turn(late);
  CHECK((other != due && (other == of(3) || other == of(4))));
  CHECK(h.ep->next_turn(late) == of(1));
  CHECK(h.ep->next_turn(late) == nullptr);
  CHECK(h.ep->consistent());
}

TEST_CASE("quic turns: one that is woken and due has one turn, also while only due ones have any") {
  hall h(2);
  connection& c = h.guests[0]->server;
  h.ep->ready(c);
  h.ep->ready(h.guests[1]->server);
  h.ep->settle(c);
  constexpr time::instant late = time::instant::max();
  CHECK(h.ep->next_turn(late, true) == &c);
  CHECK(h.ep->next_turn(late, true) == nullptr);
  CHECK(h.ep->next_turn(late) == &h.guests[1]->server);
  CHECK(h.ep->next_turn(late) == nullptr);
}

TEST_CASE("quic turns: a due timer has its turn beside a connection that is woken at each of its "
          "own") {
  hall h(3);
  h.begin();
  const connection& busy = h.guests[0]->server;
  const connection& quiet = h.guests[1]->server;
  h.say(*h.guests[1]);
  h.run(time::milliseconds(1));
  const time::instant due = quiet.next_timeout(); // its delayed ACK
  REQUIRE(due < h.world.now() + time::milliseconds(30));
  h.log.turns.clear();
  constexpr time::duration work = time::microseconds(20);
  h.log.on_turn = [&](connection& c) {
    if (&c != &busy || h.log.of(quiet) != 0 || h.log.turns.size() > 5000)
      return;
    h.world.wait(h.world.now() + work);
    h.serving->wake(c);
  };
  h.serving->wake(h.guests[0]->server);
  REQUIRE(h.run_until([&] { return h.log.of(quiet) != 0; }, time::seconds(1)));
  CHECK(h.log.of(busy) > 100);
  CHECK(h.world.now() <= due + work * 3);
}

TEST_CASE("quic turns: the connection of a datagram has the next turn, however many were woken "
          "before it") {
  constexpr std::size_t many = 400;
  hall h(many);
  h.begin();
  const std::uint64_t before = h.ep->statistics().routed;
  const connection* first_after = nullptr;
  std::size_t left = 0;
  h.log.on_turn = [&](connection& c) {
    if (h.log.turns.size() == 1)
      h.say(*h.guests[many - 1]);
    if (first_after == nullptr && h.ep->statistics().routed != before) {
      first_after = &c;
      left = many - h.log.turns.size();
    }
  };
  h.serving->wake();
  h.run(time::milliseconds(5));
  CHECK(first_after == &h.guests[many - 1]->server);
  CHECK(left > many / 2); // they still waited
}

TEST_CASE("quic turns: clients that nothing can be sent to hold up no other") {
  for (const io::error why :
       {io::error::network_unreachable, io::error::host_unreachable, io::error::connection_refused})
    for (const std::size_t lost : {3u, 10u, 100u}) {
      hall h(lost + 1, false, lost);
      h.server_socket->sending = why;
      h.begin();
      guest& good = *h.guests[lost];
      for (std::size_t i = 0; i < lost; ++i)
        hall::write_to(*h.guests[i]);
      h.serving->wake();
      const time::instant woken = h.world.now();
      time::instant first_turn = time::instant::max(); // of the good one, the last in line
      time::duration longest{};
      std::uint64_t received = 0;
      h.log.on_turn = [&](connection& c) {
        if (&c != &good.server)
          return;
        first_turn = std::min(first_turn, h.world.now());
        received = c.statistics().datagrams_received;
      };
      h.run(time::milliseconds(10));
      CHECK_EQ(first_turn, woken);
      for (int asked = 0; asked < 100; ++asked) {
        const std::uint64_t want = good.server.statistics().datagrams_received + 1;
        const time::instant at = h.world.now();
        REQUIRE(good.client.ping());
        h.post(good.client);
        REQUIRE(h.run_until([&] { return received >= want; }, time::seconds(10)));
        longest = std::max(longest, h.world.now() - at);
        h.run(time::milliseconds(10));
      }
      CHECK(longest < time::milliseconds(1));
      CHECK(h.stats.socket_errors > 2 * lost);  // each was tried again
      CHECK(h.stats.socket_errors < 50 * lost); // at its own times
      CHECK_EQ(h.stats.no_buffer, 0u);
      // One that can be reached again gets what it missed.
      const std::uint64_t sent = h.stats.datagrams_out;
      h.server_socket->bad_port = 0;
      h.run(time::seconds(3));
      CHECK(h.stats.datagrams_out >= sent + lost);
      CHECK(h.ep->consistent(true));
    }
}

TEST_CASE("quic turns: a socket without room for a datagram gets no second one in the same turn") {
  hall h(1, true, 1);
  h.server_socket->sending = io::error::no_buffer_space;
  h.begin();
  connection& c = h.guests[0]->server;
  const auto id = c.open_stream(stream_kind::bidi);
  REQUIRE(id);
  const std::vector<std::byte> data(8000); // seven datagrams, within the first window
  REQUIRE(c.write(*id, data, io::flush));
  const std::uint64_t before = h.stats.no_buffer;
  h.serving->wake(c);
  h.run(time::microseconds(1));
  CHECK_EQ(h.stats.no_buffer, before + 1);
  h.server_socket->bad_port = 0;
  const std::uint64_t sent = h.stats.datagrams_out;
  h.run(time::milliseconds(2)); // the next try
  CHECK(h.stats.datagrams_out >= sent + 6);
}

TEST_CASE(
    "quic turns: a socket that says it has no room has nothing made for it, and gets all later") {
  hall h(1, true);
  h.begin();
  connection& c = h.guests[0]->server;
  const auto id = c.open_stream(stream_kind::bidi);
  REQUIRE(id);
  const std::vector<std::byte> data(8000);
  REQUIRE(c.write(*id, data, io::flush));
  const auto made = [&] { return c.statistics().datagrams_sent; };
  const std::uint64_t before = made(), tries = h.stats.no_buffer;
  h.server_socket->room = false;
  h.serving->wake(c);
  h.run(time::milliseconds(200));
  CHECK_EQ(made(), before);
  // After 1, 2, 4 and 8 ms, and then each 16.
  CHECK(h.stats.no_buffer - tries >= 12);
  CHECK(h.stats.no_buffer - tries <= 17);
  // What comes meanwhile is heard.
  const std::uint64_t heard = h.stats.datagrams_in;
  h.say(*h.guests[0]);
  h.run(time::milliseconds(1));
  CHECK_EQ(h.stats.datagrams_in, heard + 1);
  CHECK_EQ(made(), before);
  h.server_socket->room = true;
  h.run(driver_t::longest_hold);
  CHECK(made() >= before + 6);
}

TEST_CASE("quic turns: a client whose socket has no room tries again within 16 ms") {
  hall h(1);
  connection& c = h.guests[0]->client;
  failing_socket socket{.real = std::move(*h.client_socket)};
  driver_stats stats;
  driver_t driving(socket, h.ex, h.client_pool, stats);
  turn_log log;
  io::cancel_source stop;
  const auto run = [](driver_t& by, connection& its, turn_log& with,
                      io::cancel_token until) -> task<void> { co_await by.run(its, with, until); };
  REQUIRE(h.ex.spawn(run(driving, c, log, stop.token())));
  h.run(time::milliseconds(1));
  const auto id = c.open_stream(stream_kind::uni);
  REQUIRE(id);
  REQUIRE(c.write(*id, std::array{std::byte{1}}, io::flush));
  const std::uint64_t before = stats.datagrams_out;
  socket.room = false;
  driving.wake();
  h.run(time::milliseconds(200));
  CHECK_EQ(stats.datagrams_out, before);
  CHECK(stats.no_buffer <= 17);
  REQUIRE(c.next_timeout() > h.world.now() + time::seconds(10)); // no timer knows of it
  socket.room = true;
  h.run(driver_t::longest_hold);
  CHECK_EQ(stats.datagrams_out, before + 1);
  stop.request_cancel();
  h.run(time::milliseconds(1));
}

TEST_CASE("quic turns: failed receives stop neither turns nor sending, and are no spin") {
  hall h(4);
  h.server_socket->receiving = io::error::io_failure;
  h.server_socket->failures = 1'000'000;
  h.begin();
  h.run(time::seconds(3));
  CHECK(h.server_socket->receives < 20);
  CHECK_EQ(h.stats.socket_errors, h.server_socket->receives);
  for (int i = 0; i < 10; ++i) {
    connection& c = h.guests[static_cast<std::size_t>(i % 4)]->server;
    const std::uint64_t before = c.statistics().datagrams_sent;
    REQUIRE(c.ping());
    h.serving->wake(c);
    h.run(time::microseconds(1));
    CHECK_EQ(c.statistics().datagrams_sent, before + 1);
    h.run(time::milliseconds(1));
  }
  CHECK(h.server_socket->receives < 22);
  // The pings' probe timeouts, which nobody's datagram ends, come at their times.
  time::duration latest{};
  std::size_t due = 0;
  h.log.on_turn = [&](connection& c) {
    if (c.next_timeout() > h.world.now())
      return;
    ++due;
    latest = std::max(latest, h.world.now() - c.next_timeout());
  };
  h.run(time::seconds(3));
  h.log.on_turn = nullptr;
  CHECK(due >= 4u);
  CHECK(latest < time::milliseconds(1));
  h.server_socket->failures = 0;
  h.say(*h.guests[2]);
  h.run(time::seconds(1)); // the longest rest
  CHECK_EQ(h.stats.datagrams_in, 1u);
}

TEST_CASE("quic turns: a socket that has no room to receive is asked again each 16 ms") {
  hall h(1);
  h.server_socket->receiving = io::error::no_buffer_space;
  h.server_socket->failures = 1'000'000;
  h.begin();
  h.run(time::milliseconds(100)); // the rests have grown
  const unsigned before = h.server_socket->receives;
  h.run(time::milliseconds(1600));
  CHECK(h.server_socket->receives - before >= 95u);
  CHECK(h.server_socket->receives - before <= 101u);
}

TEST_CASE("quic turns: other tasks run while no receive may begin and turns wait") {
  // Neither with a socket that fails nor with a pool that is empty from the start does a wait
  // begin a receive, which would suspend.
  for (const bool empty_pool : {false, true}) {
    hall h(1);
    std::vector<vtr::lease> held;
    for (int i = 0; empty_pool && i < 8; ++i)
      held.push_back(h.pool.try_acquire());
    if (!empty_pool) {
      h.server_socket->receiving = io::error::io_failure;
      h.server_socket->failures = 1'000'000;
    }
    std::size_t turns = 0;
    bool other_ran = false;
    h.log.on_turn = [&](connection& c) {
      h.world.wait(h.world.now() + time::microseconds(1));
      if (++turns < 10'000 && !other_ran)
        h.serving->wake(c);
    };
    const auto other = [](hall& in, bool& ran) -> task<void> {
      (void)co_await in.ex.sleep_until(in.ex.now() + time::microseconds(1), {});
      ran = true;
    };
    REQUIRE(h.ex.spawn(other(h, other_ran)));
    REQUIRE(h.ex.spawn(hall::serve(h)));
    h.run(time::milliseconds(20));
    CHECK(other_ran);
    CHECK(turns < 1000u);
  }
}

TEST_CASE("quic turns: what ICMP says of earlier datagrams holds up no datagram, and is no spin") {
  hall h(4);
  h.begin();
  h.server_socket->receiving = io::error::connection_refused;
  // One report before each datagram, as a stranger can have it.
  for (int i = 0; i < 50; ++i) {
    h.server_socket->failures = 1;
    const std::uint64_t before = h.stats.datagrams_in;
    guest& g = *h.guests[static_cast<std::size_t>(i % 4)];
    REQUIRE(g.client.ping());
    h.post(g.client);
    REQUIRE(g.client.ping());
    h.post(g.client);
    h.run(time::microseconds(1));
    CHECK_EQ(h.stats.datagrams_in, before + 2);
  }
  // Without end, and then a datagram: never more than 1 ms.
  h.server_socket->failures = 1'000'000;
  const unsigned receives = h.server_socket->receives;
  REQUIRE(h.guests[0]->client.ping());
  h.post(h.guests[0]->client);
  h.run(time::milliseconds(200));
  CHECK_EQ(h.server_socket->receives - receives, 202u); // the first two at once
  const std::uint64_t before = h.stats.datagrams_in;
  REQUIRE(h.guests[1]->client.ping());
  h.post(h.guests[1]->client);
  h.server_socket->failures = 0;
  h.run(time::milliseconds(1));
  CHECK_EQ(h.stats.datagrams_in, before + 1);
}

TEST_CASE("quic turns: a handler that wakes its connection at every turn does not keep the driver "
          "from receiving") {
  hall h(10);
  h.begin();
  const connection& other = h.guests[8]->server;
  bool given_up = false;
  h.log.on_turn = [&](connection& c) {
    given_up = given_up || h.log.turns.size() == 1000;
    if (&c == &h.guests[2]->server && h.log.of(other) == 0 && !given_up)
      h.serving->wake(c);
  };
  h.serving->wake(h.guests[2]->server);
  h.say(*h.guests[8]);
  h.run(time::milliseconds(5));
  CHECK_EQ(h.log.of(other), 1u);
  CHECK(!given_up);
  CHECK(h.log.turns.size() > 2);
}

TEST_CASE("quic turns: a connection with more than 64 datagrams to send has another turn for the "
          "rest, with nothing arriving") {
  hall h(1, true);
  guest& g = *h.guests[0];
  const auto id = g.server.open_stream(stream_kind::uni);
  REQUIRE(id.has_value());
  const std::vector<std::byte> bytes(100'000, std::byte{3});
  std::vector<std::byte> in(bytes.size());
  for (int round = 0; round < 12; ++round) { // the congestion window grows
    REQUIRE(g.server.write(*id, bytes, io::flush) == bytes.size());
    std::size_t got = 0;
    for (int step = 0; step < 40 && got < bytes.size(); ++step) {
      h.talk(g);
      bool fin = false;
      const auto n = g.client.read(*id, std::span(in).subspan(got), fin);
      got += n.value_or(0);
      h.world.wait(h.world.now() + time::milliseconds(30)); // a delayed ACK
      g.client.on_timeout(h.world.now());
      g.server.on_timeout(h.world.now());
    }
    REQUIRE(got == bytes.size());
    h.talk(g);
  }
  h.begin();
  const std::uint64_t before = g.server.statistics().datagrams_sent;
  REQUIRE(g.server.write(*id, bytes, io::flush) == bytes.size());
  h.serving->wake(g.server);
  h.run(time::milliseconds(1));
  CHECK(g.server.statistics().datagrams_sent - before > 80);
  CHECK_EQ(h.log.turns.size(), 2u);
  CHECK(h.ep->consistent(true));
}

TEST_CASE("quic turns: connections that found no buffer send when there is one again, long before "
          "a timer of theirs, and meanwhile nothing spins") {
  hall h(10);
  h.begin();
  std::vector<vtr::lease> taken;
  bool scarce = true;
  h.log.on_turn = [&](connection&) {
    while (scarce) {
      vtr::lease next = h.pool.try_acquire();
      if (next.empty())
        break;
      taken.push_back(std::move(next));
    }
  };
  const auto sent = [&](std::size_t i) { return h.guests[i]->server.statistics().datagrams_sent; };
  const std::uint64_t before3 = sent(3), before4 = sent(4);
  hall::write_to(*h.guests[3]);
  hall::write_to(*h.guests[4]);
  h.serving->wake(h.guests[3]->server);
  h.serving->wake(h.guests[4]->server);
  h.run(time::milliseconds(200));
  CHECK_EQ(sent(3), before3);
  CHECK_EQ(sent(4), before4);
  CHECK(h.stats.no_buffer != 0);
  CHECK(h.log.turns.size() < 40);
  // A datagram that comes now is dropped and counted; nothing hangs on it.
  const std::uint64_t dropped = h.stats.no_buffer;
  h.say(*h.guests[5]);
  h.run(time::milliseconds(1));
  CHECK(h.stats.no_buffer > dropped);
  CHECK_EQ(h.log.of(h.guests[5]->server), 0u);

  scarce = false;
  taken.clear();
  REQUIRE(h.guests[3]->server.next_timeout() > h.world.now() + time::seconds(10));
  h.run(driver_t::longest_hold + time::milliseconds(1));
  CHECK_EQ(sent(3), before3 + 1);
  CHECK_EQ(sent(4), before4 + 1);
  CHECK(h.ep->consistent(true));
}
