// Who has a turn at a server of many connections, and when: the driver's serve over an endpoint
// whose clients are driven by hand here, on the simulator's datagram sockets and virtual time.
#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/quic/adapter.hpp>

#include <vtr/quic/testing/fake_tls.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;

namespace {

using small_storage = connection_storage<6, 1024, 1024, 16>;
// For more than 64 datagrams on their way.
using large_storage = connection_storage<6, 131072, 1024, 128>;
using driver_t = driver<sim::legacy::datagram_socket, exec::executor>;

// A client and the server's connection of its slot.
struct guest {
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

// A server with `count` connections that are established and quiet, all from one address.
struct hall {
  explicit hall(std::size_t count, bool large = false) {
    for (std::size_t i = 0; i < count; ++i) {
      guests.push_back(std::make_unique<guest>(large));
      slots.push_back(&guests.back()->server);
    }
    ep.emplace(endpoint_config{.connection = cfg, .tls = {this, &session_of}},
               std::span<connection* const>(slots));
    server_socket.emplace(*sim::legacy::datagram_socket::bind(net, server_at));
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
        (void)ep->receive(std::span(d).first(n), to_path(client_at), world.now(), reply);
      for (std::size_t n = 0; (n = g.server.send(d, world.now()).size) != 0; any = true)
        g.client.receive(std::span(d).first(n), to_path(server_at), 0, world.now());
    }
  }

  // One byte on a new stream of the client's, sent through the socket.
  void say(guest& g) {
    const auto id = g.client.open_stream(stream_kind::uni);
    REQUIRE(id.has_value());
    const std::array byte{std::byte{1}};
    REQUIRE(g.client.write(*id, byte, io::write_option::flush).has_value());
    post(g.client);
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
    REQUIRE(g.server.write(*id, byte, io::write_option::flush).has_value());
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
  fixed_buffer_pool<2048, 64> client_pool;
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
  std::optional<sim::legacy::datagram_socket> server_socket, client_socket;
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
    REQUIRE(g->client.write(*id, byte, io::write_option::flush).has_value());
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
    // There are always three more on their way.
    while (waiting != 0 && posted < routed + 3 && posted < many)
      h.say(*h.guests[posted++]);
  };
  h.serving->wake();
  h.run(time::milliseconds(5));
  CHECK_EQ(waiting, 0u);
  CHECK(came > many / 4); // not one datagram in 64 turns
  CHECK(came < many * 5 / 8);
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
    REQUIRE(g.server.write(*id, bytes, io::write_option::flush) == bytes.size());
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
  REQUIRE(g.server.write(*id, bytes, io::write_option::flush) == bytes.size());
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
    for (vtr::lease l; scarce && !(l = h.pool.try_acquire()).empty();)
      taken.push_back(std::move(l));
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
