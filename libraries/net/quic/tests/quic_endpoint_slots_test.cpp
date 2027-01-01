// Slots that come and go while the endpoint serves: they are added and taken from inside
// tls_factory::make, places without a connection are null, and a handshake whose client has
// proven nothing gives way to who asks from outside.
#include <algorithm>
#include <memory>
#include <optional>
#include <vector>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/testing/testing.hpp>

#include "util.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;
using namespace quic_test;

namespace {

struct slot {
  std::unique_ptr<storage> kept = std::make_unique<storage>();
  connection conn{kept->memory()};
  fake_tls tls{{.side = role::server, .seed = 7}};
};

// Has one slot more as soon as the last one is given out.
struct growing {
  random::seeded_source ent{3};
  std::array<std::byte, 32> key{};
  config cfg{.entropy = random::entropy_ref(ent), .static_key = key};
  std::vector<std::unique_ptr<slot>> slots;
  std::vector<connection*> table;
  bool grows = true;
  bool has_memory = true;   // for one more session
  int most_unproven = 1000; // with more there is no session
  int ended = 0;
  std::unique_ptr<endpoint> ep;
  instant now{5'000'000'000};

  std::array<closed_connection, 1> records{};

  explicit growing(time::duration handshake_timeout = time::seconds(10)) {
    cfg.handshake_timeout = handshake_timeout;
    slots.push_back(std::make_unique<slot>());
    table.push_back(&slots[0]->conn);
    ep = std::make_unique<endpoint>(
        endpoint_config{.connection = cfg,
                        .tls = {this, &growing::make, &growing::done, &growing::make_room}},
        std::span<connection* const>(table), records);
  }
  // The table moves, as it does when it has to become larger.
  void add() {
    std::vector<connection*> larger(table);
    slots.push_back(std::make_unique<slot>());
    larger.push_back(&slots.back()->conn);
    ep->use_slots(larger);
    table.swap(larger);
    ep->add_slot(table.size() - 1);
  }
  std::size_t take() {
    const std::size_t before = ep->free_slots();
    connection* const c = ep->take_slot();
    REQUIRE(c != nullptr);
    CHECK_EQ(ep->free_slots(), before - 1); // also while it lives on
    const std::size_t at = endpoint::slot_of(*c);
    table[at] = nullptr;
    slots[at].reset();
    return at;
  }
  static tls_session* make(void* ctx, std::size_t i) noexcept {
    auto* g = static_cast<growing*>(ctx);
    if (!g->has_memory || g->too_many() != 0)
      return nullptr;
    if (g->grows && g->ep->free_slots() == 1)
      g->add();
    return &g->slots[i]->tls;
  }
  static void done(void* ctx, std::size_t) noexcept { ++static_cast<growing*>(ctx)->ended; }
  [[nodiscard]] std::size_t too_many() const noexcept {
    return static_cast<std::size_t>(std::max(0, static_cast<int>(ep->unproven()) - most_unproven));
  }
  static std::optional<gave_way> make_room(void* ctx, endpoint& of, instant now,
                                           std::span<std::byte> farewell) noexcept {
    return of.make_room(static_cast<growing*>(ctx)->too_many(), now, farewell);
  }

  std::array<std::byte, 1500> reply{};
  endpoint::outcome comes(std::vector<std::byte>& datagram, std::uint8_t host) {
    return ep->receive(datagram, addr(host, 1), now, reply);
  }
};

// A client's first datagram.
struct first_flight {
  random::seeded_source ent;
  std::array<std::byte, 32> key{};
  std::unique_ptr<storage> st = std::make_unique<storage>();
  connection c{st->memory()};
  fake_tls tls;
  std::vector<std::byte> bytes;
  first_flight(std::uint64_t seed, instant now)
      : ent(seed), tls({.seed = static_cast<std::uint8_t>(seed)}) {
    const config cfg{.entropy = random::entropy_ref(ent), .static_key = key};
    REQUIRE(c.connect(cfg, tls, addr(2, 443), now));
    bytes = next(now);
    REQUIRE(bytes.size() >= 1200);
  }
  std::vector<std::byte> next(instant now) {
    std::vector<std::byte> out(1500);
    out.resize(c.send(out, now).size);
    return out;
  }
  // The datagram that closes the connection before anything came back: anybody can forge it.
  std::vector<std::byte> closes(instant now) {
    c.close(1);
    std::vector<std::byte> out = next(now);
    REQUIRE(!out.empty());
    return out;
  }
};

} // namespace

TEST_CASE("quic slots: each client gets one when they are added as they run out") {
  growing g;
  std::vector<connection*> theirs;
  std::vector<std::unique_ptr<first_flight>> clients;
  for (std::uint8_t i = 0; i < 40; ++i) {
    clients.push_back(std::make_unique<first_flight>(20u + i, g.now));
    const auto got = g.comes(clients.back()->bytes, i);
    REQUIRE(got.accepted);
    theirs.push_back(got.conn);
    CHECK(g.ep->consistent());
  }
  CHECK_EQ(g.ep->unproven(), 40u);
  CHECK_EQ(g.ep->in_use(), 40u);
  CHECK_EQ(g.ep->free_slots(), 1u);
  CHECK_EQ(g.ep->statistics().retries, 0u);
  // The table has moved; each datagram still finds its connection.
  for (std::uint8_t i = 0; i < 40; ++i)
    CHECK(g.comes(clients[i]->bytes, i).conn == theirs[i]);
}

TEST_CASE("quic slots: what is free is taken back, its place stays empty and is filled again") {
  growing g;
  g.add();
  g.add();
  g.grows = false;
  first_flight one(21, g.now);
  const auto its = g.comes(one.bytes, 1);
  REQUIRE(its.accepted);
  const std::size_t gone = g.take();
  CHECK(gone != endpoint::slot_of(*its.conn));
  CHECK(g.ep->consistent());
  CHECK_EQ(g.ep->in_use(), 1u);
  CHECK_EQ(g.ep->free_slots(), 1u);
  (void)g.take();
  CHECK(g.ep->take_slot() == nullptr); // the one in use is nobody's to take
  CHECK(g.comes(one.bytes, 1).conn == its.conn);

  g.slots[gone] = std::make_unique<slot>();
  g.table[gone] = &g.slots[gone]->conn;
  g.ep->add_slot(gone);
  first_flight two(22, g.now);
  const auto next = g.comes(two.bytes, 2);
  REQUIRE(next.accepted);
  CHECK(next.conn == g.table[gone]);
  CHECK(g.ep->consistent());
}

TEST_CASE("quic slots: one taken back is the one that has been free for the longest") {
  growing g;
  g.add();
  g.add();
  // The last one added is the next to be given out.
  CHECK_EQ(g.take(), 0u);
  CHECK_EQ(g.take(), 1u);
  CHECK(g.ep->consistent());
}

TEST_CASE("quic slots: the oldest unproven handshake gives way, and no proven one") {
  growing g;
  first_flight a(21, g.now), b(22, g.now);
  connection* const first = g.comes(a.bytes, 1).conn;
  g.now += time::milliseconds(1);
  connection* const second = g.comes(b.bytes, 2).conn;
  REQUIRE(g.ep->unproven() == 2u);
  std::array<std::byte, 1500> farewell{};
  const auto gone = g.ep->drop_unproven(g.now, farewell);
  CHECK(gone.conn == first);
  CHECK(gone.to == addr(1, 1));
  CHECK(first->state() == conn_state::idle);
  CHECK(second->state() == conn_state::handshaking);
  CHECK_EQ(g.ended, 1);
  CHECK_EQ(g.ep->unproven(), 1u);
  CHECK_EQ(g.ep->statistics().evicted, 1u);
  CHECK(g.ep->consistent());
  // Its client hears it, in one datagram.
  REQUIRE(gone.size != 0);
  CHECK(gone.size <= 3 * a.bytes.size());
  a.c.receive(std::span(farewell).first(gone.size), addr(2, 443), 0, g.now);
  CHECK(a.c.state() == conn_state::draining);
  CHECK_EQ(a.c.close_reason().code,
           static_cast<std::uint64_t>(transport_error::connection_refused));
  CHECK(g.ep->drop_unproven(g.now, farewell).conn == second);
  CHECK(g.ep->drop_unproven(g.now, farewell).conn == nullptr);
}

TEST_CASE("quic slots: what closed before its address was proven stays unproven, and gives way "
          "before any handshake, in silence") {
  for (const bool in_two : {false, true}) { // its close comes with a datagram of its own, or later
    growing g;
    first_flight honest(21, g.now), forged(22, g.now);
    connection* const live = g.comes(honest.bytes, 1).conn;
    g.now += time::milliseconds(1);
    std::vector<std::byte> bytes = forged.bytes;
    connection* const its = g.comes(bytes, 2).conn;
    REQUIRE(its != nullptr);
    auto close = forged.closes(g.now);
    if (in_two) {
      (void)its->send(g.reply, g.now); // it has answered the first one
      g.now += time::milliseconds(1);
    }
    CHECK(g.comes(close, 2).conn == its);
    REQUIRE(its->state() == conn_state::draining);
    CHECK_EQ(g.ep->unproven(), 2u);
    CHECK_EQ(g.ep->closing(), 0u);
    CHECK(g.ep->consistent());
    std::array<std::byte, 1500> farewell{};
    const auto gone = g.ep->drop_unproven(g.now, farewell);
    CHECK(gone.conn == its);
    CHECK_EQ(gone.size, 0u);
    CHECK(live->state() == conn_state::handshaking);
    CHECK_EQ(g.ep->unproven(), 1u);
    CHECK(g.ep->consistent());
  }
}

// Who is asked for a proof of its address, and has it.
endpoint::outcome comes_with_a_proof(growing& g, first_flight& c, std::uint8_t host) {
  const auto asked = g.comes(c.bytes, host);
  REQUIRE(!asked.accepted);
  REQUIRE(asked.reply != 0);
  c.c.receive(std::span(g.reply).first(asked.reply), addr(2, 443), 0, g.now);
  auto again = c.next(g.now);
  return g.comes(again, host);
}

TEST_CASE("quic slots: as many unproven handshakes give way as a limit takes, or none") {
  growing server;
  endpoint& ep = *server.ep;
  std::vector<std::unique_ptr<first_flight>> forged;
  for (std::uint8_t i = 0; i < 5; ++i) {
    forged.push_back(std::make_unique<first_flight>(30u + i, server.now));
    REQUIRE(server.comes(forged.back()->bytes, 10 + i).accepted);
    server.now += time::milliseconds(1);
  }
  first_flight early(21, server.now), other(22, server.now), vain(23, server.now),
      late(24, server.now);
  const auto nobody_goes = [&](first_flight& who, std::uint8_t host) {
    const auto got = comes_with_a_proof(server, who, host);
    CHECK(!got.accepted);
    CHECK_EQ(got.evicted.host_len, 0u);
    CHECK_EQ(ep.unproven(), 5u);
    CHECK_EQ(ep.statistics().evicted, 0u);
    return got.reply;
  };
  server.most_unproven = 2;            // three of the five have to end
  CHECK_EQ(nobody_goes(early, 1), 0u); // all are young: the client comes again
  server.now += endpoint::unproven_for - time::microseconds(3500);
  CHECK_EQ(nobody_goes(other, 2), 0u); // two are old enough
  CHECK_EQ(ep.statistics().put_off, 2u);
  server.now += endpoint::unproven_for;
  server.most_unproven = -1; // without all five there is no session either
  CHECK(nobody_goes(vain, 3) != 0);
  CHECK_EQ(ep.statistics().refused, 1u);

  server.most_unproven = 2;
  const auto came = comes_with_a_proof(server, late, 4);
  CHECK(came.accepted);
  CHECK_EQ(ep.unproven(), 2u); // and no more than it takes
  // The last one that gave way is told.
  REQUIRE(came.reply != 0);
  CHECK(came.evicted == addr(12, 1));
  forged[2]->c.receive(std::span(server.reply).first(came.reply), addr(2, 443), 0, server.now);
  CHECK(forged[2]->c.state() == conn_state::draining);
  CHECK(ep.consistent());
}

TEST_CASE(
    "quic slots: without memory one handshake gives way, and is told also when it is too few") {
  for (const std::size_t before : {5u, 1u}) { // with one, nobody is left who could give way later
    growing server;
    endpoint& ep = *server.ep;
    std::vector<std::unique_ptr<first_flight>> there;
    for (std::uint8_t i = 0; i < before; ++i) {
      there.push_back(std::make_unique<first_flight>(30u + i, server.now));
      REQUIRE(server.comes(there.back()->bytes, 10 + i).accepted);
    }
    first_flight comes(21, server.now);
    server.now += endpoint::unproven_for;
    server.has_memory = false;
    const auto got = comes_with_a_proof(server, comes, 1);
    CHECK(!got.accepted);
    CHECK_EQ(ep.unproven(), before - 1);
    CHECK_EQ(ep.statistics().put_off, 1u);
    CHECK_EQ(ep.statistics().refused, 0u);
    REQUIRE(got.reply != 0);
    CHECK(got.evicted == addr(10, 1));
    there[0]->c.receive(std::span(server.reply).first(got.reply), addr(2, 443), 0, server.now);
    CHECK(there[0]->c.state() == conn_state::draining);
    CHECK(ep.consistent());
  }
}

TEST_CASE("quic slots: for want of memory a handshake of which nothing could be read ends too, "
          "in silence") {
  growing server;
  endpoint& ep = *server.ep;
  first_flight broken(30, server.now), other(31, server.now), comes(21, server.now);
  broken.bytes.back() ^= std::byte{1};
  connection* const its = server.comes(broken.bytes, 10).conn;
  REQUIRE(its != nullptr);
  REQUIRE(its->statistics().packets_received == 0u);
  server.now += time::milliseconds(1);
  connection* const next = server.comes(other.bytes, 11).conn;
  REQUIRE(next != nullptr);
  server.now += endpoint::unproven_for;
  server.has_memory = false;
  const auto got = comes_with_a_proof(server, comes, 1);
  CHECK(!got.accepted);
  CHECK_EQ(got.reply, 0u); // nobody is told: the client comes again
  CHECK_EQ(ep.statistics().put_off, 1u);
  CHECK_EQ(ep.statistics().evicted, 1u);
  CHECK(its->state() == conn_state::idle);
  CHECK(next->state() == conn_state::handshaking);
  CHECK(ep.consistent());
}

TEST_CASE("quic slots: a handshake whose client answered from its address ends for nobody") {
  growing g;
  g.grows = false;
  // The server's part is too long for one datagram, so the first answer is no Finished.
  g.slots[0]->tls = fake_tls({.side = role::server, .seed = 7, .padding = 2000});
  first_flight a(21, g.now), comes(22, g.now);
  connection* const its = g.comes(a.bytes, 1).conn;
  REQUIRE(its != nullptr);
  std::array<std::byte, 1500> out{};
  const auto first = its->send(out, g.now);
  REQUIRE(first.size != 0);
  a.c.receive(std::span(out).first(first.size), addr(2, 443), 0, g.now);
  auto answer = a.next(g.now);
  REQUIRE(!answer.empty());
  CHECK_EQ(g.ep->unproven(), 1u);
  CHECK(g.comes(answer, 1).conn == its);
  REQUIRE(its->address_validated());
  REQUIRE(its->state() == conn_state::handshaking);
  CHECK_EQ(g.ep->unproven(), 0u);
  g.now += endpoint::unproven_for;
  const auto got = comes_with_a_proof(g, comes, 2);
  CHECK(!got.accepted);
  CHECK_EQ(got.evicted.host_len, 0u);
  CHECK(its->state() == conn_state::handshaking);
  CHECK_EQ(g.ep->statistics().evicted, 0u);
  CHECK(g.ep->consistent());
}

TEST_CASE("quic slots: without a time for handshakes one still gives way after what has closed") {
  growing g(time::duration::zero());
  g.add();
  g.grows = false;
  first_flight there(21, g.now), waits(22, g.now), comes(23, g.now);
  g.ep->require_retry(true);
  const auto in = comes_with_a_proof(g, there, 1);
  REQUIRE(in.accepted);
  g.ep->require_retry(false);
  const auto unproven = g.comes(waits.bytes, 2);
  REQUIRE(unproven.accepted);
  in.conn->close(0);
  REQUIRE(g.ep->closing() == 1u);
  const auto got = comes_with_a_proof(g, comes, 3);
  CHECK(got.accepted);
  CHECK(got.conn == in.conn);
  CHECK(unproven.conn->state() == conn_state::handshaking);
}

TEST_CASE("quic slots: a client gets the slot of what closed unproven at once") {
  growing g;
  g.grows = false;
  first_flight forged(22, g.now), honest(21, g.now);
  connection* const its = g.comes(forged.bytes, 2).conn;
  REQUIRE(its != nullptr);
  auto close = forged.closes(g.now);
  (void)g.comes(close, 2);
  REQUIRE(its->state() == conn_state::draining);
  // No slot is free, so it is asked for a proof; with that it need not wait for unproven_for.
  const auto got = comes_with_a_proof(g, honest, 1);
  CHECK(got.accepted);
  CHECK(got.conn == its);
  CHECK_EQ(got.reply, 0u);
  CHECK_EQ(g.ep->statistics().evicted, 1u);
  CHECK(g.ep->consistent());
}

TEST_CASE("quic slots: a client that moved and then closes is no stranger's handshake") {
  harness h;
  REQUIRE(h.start());
  REQUIRE(h.run_until([&] { return h.server.handshake_confirmed(); }));
  REQUIRE(h.client.ping()); // its router gives it another address
  std::array<std::byte, 1500> out{}, reply{};
  const auto d = h.client.send(out, h.now);
  REQUIRE(d.size != 0);
  (void)h.ep->receive(std::span(out).first(d.size), addr(77, 1), h.now, reply);
  REQUIRE(!h.server.address_validated()); // the path is new
  h.server.close(0);
  CHECK_EQ(h.ep->closing(), 1u);
  CHECK_EQ(h.ep->unproven(), 0u);
  CHECK(h.ep->consistent());
}

TEST_CASE("quic slots: a proven client is counted apart, and so is one that closes") {
  harness h;
  REQUIRE(h.start());
  REQUIRE(h.run_until([&] { return h.server.handshake_confirmed(); }));
  CHECK_EQ(h.ep->unproven(), 0u);
  CHECK_EQ(h.ep->closing(), 0u);
  CHECK_EQ(h.ep->in_use(), 1u);
  std::array<std::byte, 1500> farewell{};
  CHECK(h.ep->drop_unproven(h.now, farewell).conn == nullptr);
  h.server.close(0);
  (void)h.flush();
  CHECK_EQ(h.ep->closing(), 1u);
  CHECK_EQ(h.ep->in_use(), 1u);
  CHECK(h.ep->consistent());
}

TEST_CASE("quic slots: whether each client proves its address first can change") {
  growing g;
  g.ep->require_retry(true);
  first_flight a(21, g.now), b(22, g.now);
  CHECK(!g.comes(a.bytes, 1).accepted);
  CHECK_EQ(g.ep->statistics().retries, 1u);
  g.ep->require_retry(false);
  CHECK(g.comes(b.bytes, 2).accepted);
}

TEST_CASE("quic slots: an endpoint that takes no clients refuses each one and keeps nothing") {
  for (const bool proves_addresses : {false, true}) { // no client is asked for that in vain
    growing g;
    first_flight a(21, g.now), b(22, g.now);
    REQUIRE(g.comes(a.bytes, 1).accepted);
    g.ep->require_retry(proves_addresses);
    g.ep->take_clients(false);
    const auto got = g.comes(b.bytes, 2);
    CHECK(!got.accepted);
    CHECK_EQ(g.ep->in_use(), 1u);
    CHECK_EQ(g.ep->statistics().refused, 1u);
    REQUIRE(got.reply != 0);
    b.c.receive(std::span(g.reply).first(got.reply), addr(2, 443), 0, g.now);
    CHECK_EQ(b.c.close_reason().code,
             static_cast<std::uint64_t>(transport_error::connection_refused));
    auto more = a.next(g.now); // the one that was there goes on
    if (!more.empty())
      CHECK(g.comes(more, 1).conn != nullptr);
    g.ep->require_retry(false);
    g.ep->take_clients(true);
    first_flight c(23, g.now);
    CHECK(g.comes(c.bytes, 3).accepted);
    CHECK(g.ep->consistent());
  }
}

TEST_CASE("quic slots: a connection is live from its first datagram to its close") {
  harness h;
  CHECK_EQ(h.ep->live(), 0u);
  REQUIRE(h.start());
  REQUIRE(h.run_until([&] { return h.server.state() == conn_state::handshaking; }));
  CHECK_EQ(h.ep->live(), 1u);
  REQUIRE(h.run_until([&] { return h.server.handshake_confirmed(); }));
  CHECK_EQ(h.ep->live(), 1u);
  h.server.close(0);
  CHECK_EQ(h.ep->live(), 0u);
  CHECK_EQ(h.ep->in_use(), 1u);
  CHECK(h.ep->consistent());

  growing g; // one that gives way, and one that closes before its address is proven
  first_flight a(21, g.now), b(22, g.now);
  REQUIRE(g.comes(a.bytes, 1).accepted);
  REQUIRE(g.comes(b.bytes, 2).accepted);
  CHECK_EQ(g.ep->live(), 2u);
  std::array<std::byte, 1500> farewell{};
  CHECK(g.ep->drop_unproven(g.now, farewell).conn != nullptr);
  CHECK_EQ(g.ep->live(), 1u);
  auto last = b.closes(g.now);
  (void)g.comes(last, 2);
  CHECK_EQ(g.ep->live(), 0u);
  CHECK_EQ(g.ep->in_use(), 1u);
  CHECK(g.ep->consistent());

  growing destroys; // the program, a connection that lives
  first_flight c(23, destroys.now);
  REQUIRE(destroys.comes(c.bytes, 1).accepted);
  CHECK_EQ(destroys.ep->live(), 1u);
  destroys.table[0] = nullptr;
  destroys.slots[0].reset();
  CHECK_EQ(destroys.ep->live(), 0u);
}
