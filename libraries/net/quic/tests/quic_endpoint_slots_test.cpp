// Slots that come and go while the endpoint serves: they are added and taken from inside
// tls_factory::make, places without a connection are null, and a handshake whose client has
// proven nothing gives way to who asks from outside.
#include <memory>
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
  int ended = 0;
  std::unique_ptr<endpoint> ep;
  instant now{5'000'000'000};

  growing() {
    slots.push_back(std::make_unique<slot>());
    table.push_back(&slots[0]->conn);
    ep = std::make_unique<endpoint>(
        endpoint_config{.connection = cfg, .tls = {this, &growing::make, &growing::done}},
        std::span<connection* const>(table));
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
    if (g->grows && g->ep->free_slots() == 1)
      g->add();
    return &g->slots[i]->tls;
  }
  static void done(void* ctx, std::size_t) noexcept { ++static_cast<growing*>(ctx)->ended; }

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
    bytes.resize(1500);
    bytes.resize(c.send(bytes, now).size);
    REQUIRE(bytes.size() >= 1200);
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
  CHECK(g.ep->drop_unproven());
  CHECK(first->state() == conn_state::idle);
  CHECK(second->state() == conn_state::handshaking);
  CHECK_EQ(g.ended, 1);
  CHECK_EQ(g.ep->unproven(), 1u);
  CHECK_EQ(g.ep->statistics().evicted, 1u);
  CHECK(g.ep->consistent());
  CHECK(g.ep->drop_unproven());
  CHECK(!g.ep->drop_unproven());
}

TEST_CASE("quic slots: a proven client is counted apart, and so is one that closes") {
  harness h;
  REQUIRE(h.start());
  REQUIRE(h.run_until([&] { return h.server.handshake_confirmed(); }));
  CHECK_EQ(h.ep->unproven(), 0u);
  CHECK_EQ(h.ep->closing(), 0u);
  CHECK_EQ(h.ep->in_use(), 1u);
  CHECK(!h.ep->drop_unproven());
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
