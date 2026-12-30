// What an endpoint finds its connections by: no memory for it, an ID that somebody has already,
// and connections that move to another endpoint or outlive theirs.
#include <array>
#include <memory>
#include <optional>
#include <vector>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/endpoint.hpp>
#include <vtr/quic/testing/fake_tls.hpp>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>

#include "peer.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;
using namespace quic_test;
using vtr::refused_frames::refuse_nth;

namespace {

// Entropy that gives `same`, when it is set, to who asks for an ID of four bytes; `times` as
// often, and counts.
struct repeating_entropy {
  random::seeded_source source{21};
  std::optional<std::array<std::byte, 4>> same{};
  int times = 0;
  bool fill(std::span<std::byte> out) noexcept {
    if (out.size() == 4 && same && times > 0) {
      --times;
      std::copy(same->begin(), same->end(), out.begin());
      return true;
    }
    return source.fill(out);
  }
};

struct client_side {
  storage memory;
  connection conn{memory.memory()};
  fake_tls tls;
  path_address at;
  explicit client_side(std::uint8_t number)
      : tls({.seed = number}), at(addr(2, static_cast<std::uint16_t>(1000 + number))) {}
};

// Two slots, and clients driven by hand.
struct rig {
  explicit rig(std::size_t id_length = 8) {
    server_cfg.local_cid_length = id_length;
    client_cfg.active_connection_id_limit = 8;
    ep.emplace(settings(), slots);
  }
  endpoint_config settings() {
    return {.connection = server_cfg,
            .tls = {this, +[](void* self, std::size_t slot) noexcept -> tls_session* {
                      fake_tls& made = static_cast<rig*>(self)->tls[slot];
                      made = fake_tls({.side = role::server,
                                       .seed = 9,
                                       .padding = static_cast<rig*>(self)->padding});
                      return &made;
                    }}};
  }
  std::vector<std::byte> initial(client_side& c) {
    REQUIRE(c.conn.connect(client_cfg, c.tls, addr(1, 443), now));
    return next(c);
  }
  std::vector<std::byte> next(client_side& c) {
    std::vector<std::byte> d(1500);
    d.resize(c.conn.send(d, now).size);
    return d;
  }
  // All that a client and the connection in `slot` have to say to each other now.
  void talk(client_side& c, connection& server) {
    std::array<std::byte, 1500> d{}, reply{};
    for (bool any = true; any;) {
      any = false;
      for (std::size_t n = 0; (n = c.conn.send(d, now).size) != 0; any = true)
        (void)ep->receive(std::span(d).first(n), c.at, now, reply);
      for (std::size_t n = 0; (n = server.send(d, now).size) != 0; any = true)
        c.conn.receive(std::span(d).first(n), addr(1, 443), 0, now);
    }
  }
  connection& come(client_side& c) {
    std::array<std::byte, 1500> reply{};
    auto d = initial(c);
    const auto got = ep->receive(d, c.at, now, reply);
    REQUIRE(got.accepted);
    talk(c, *got.conn);
    REQUIRE(got.conn->handshake_confirmed());
    return *got.conn;
  }

  repeating_entropy entropy;
  std::array<std::byte, 32> key{std::byte{3}};
  config server_cfg{.entropy = random::entropy_ref(entropy), .static_key = key};
  random::seeded_source client_entropy{22};
  config client_cfg{.entropy = random::entropy_ref(client_entropy), .static_key = key};
  storage memory[2];
  std::optional<connection> first{memory[0].memory()}, second{memory[1].memory()};
  fake_tls tls[2] = {fake_tls{{.side = role::server}}, fake_tls{{.side = role::server}}};
  std::size_t padding = 0; // of the server's part of the next handshakes
  connection* slots[2] = {&*first, &*second};
  instant now{5'000'000'000};
  std::optional<endpoint> ep;
};

std::size_t ids_of(const connection& c) {
  std::array<connection_id, max_local_cids + 1> ids;
  return c.routing_cids(ids);
}

} // namespace

TEST_CASE("quic endpoint: a client does not come in while there is no memory to find it by, and "
          "does when there is") {
  // Also when there is some again a moment later: it would have an ID of ours, but its next
  // Initial would find nobody.
  for (const std::size_t refusals : {refuse_nth::every_later, std::size_t{1}}) {
    rig r;
    client_side a(1);
    std::array<std::byte, 1500> reply{};
    auto d = r.initial(a);
    auto again = d;
    {
      refuse_nth none(1, refusals);
      const auto got = r.ep->receive(d, a.at, r.now, reply);
      CHECK(none.refused() != 0);
      CHECK(got.conn == nullptr);
      CHECK(got.reply != 0); // a Retry, as when there is no slot
      CHECK_EQ(r.ep->statistics().retries, 1u);
      CHECK(r.first->state() == conn_state::idle);
      CHECK(r.ep->consistent());
    }
    CHECK(r.ep->receive(again, a.at, r.now, reply).accepted);
    CHECK(r.ep->consistent());
  }
}

TEST_CASE("quic endpoint: a client does not come in when there is memory for an ID of ours and "
          "none for its own first one") {
  rig r;
  client_side a(1), b(2);
  r.client_cfg.active_connection_id_limit = 7; // the index begins with room for eight
  REQUIRE(ids_of(r.come(a)) == 7);
  std::array<std::byte, 1500> reply{};
  auto d = r.initial(b);
  auto again = d;
  {
    refuse_nth none(1, refuse_nth::every_later);
    CHECK(r.ep->receive(d, b.at, r.now, reply).conn == nullptr);
    CHECK(none.refused() != 0);
  }
  CHECK_EQ(r.ep->statistics().retries, 1u);
  CHECK(r.second->state() == conn_state::idle);
  CHECK(r.ep->consistent());
  CHECK(r.ep->receive(again, b.at, r.now, reply).accepted);
}

TEST_CASE("quic endpoint: a first ID that comes again after its connection has closed leaves the "
          "old record") {
  std::array<closed_connection, 1> closed;
  rig server;
  server.ep.emplace(server.settings(), server.slots, closed);
  client_side stays(9), a(1), other(2), again(3);
  (void)server.come(stays); // so one slot is left
  // A client that has answered the first datagram of a long handshake, so that its address is
  // proven (one that is not leaves no record), and the server closes.
  server.padding = 3000;
  std::array<std::byte, 1500> d{}, reply{};
  const auto refused = [&](client_side& c) {
    auto initial = server.initial(c);
    auto got = server.ep->receive(initial, c.at, server.now, reply);
    if (!got.accepted) { // a Retry, since no slot is free
      c.conn.receive(std::span(reply).first(got.reply), addr(1, 443), 0, server.now);
      initial = server.next(c);
      got = server.ep->receive(initial, c.at, server.now, reply);
    }
    REQUIRE(got.accepted);
    const std::size_t first = server.second->send(d, server.now).size;
    c.conn.receive(std::span(d).first(first), addr(1, 443), 0, server.now);
    for (std::size_t n = 0; (n = c.conn.send(d, server.now).size) != 0;)
      (void)server.ep->receive(std::span(d).first(n), c.at, server.now, reply);
    REQUIRE(server.second->address_validated());
    REQUIRE(server.second->state() == conn_state::handshaking);
    server.second->close(1);
    REQUIRE(server.second->send(d, server.now).size != 0);
  };
  server.client_entropy = random::seeded_source(5);
  refused(a);
  refused(other);
  REQUIRE(server.ep->statistics().retired == 1);
  REQUIRE(closed[0].cid_count == 2); // ours and the client's
  server.now += time::seconds(20);
  server.second->on_timeout(server.now);
  REQUIRE(server.second->state() == conn_state::closed);
  server.client_entropy = random::seeded_source(5); // the same first ID
  refused(again);
  CHECK_EQ(closed[0].cid_count, 1);
  CHECK(server.ep->consistent());
}

TEST_CASE("quic endpoint: the reset token of the ID in use is known, also after the client retired "
          "the one before") {
  established<> e;
  const auto next = [&](std::uint64_t sequence, std::uint8_t mark) {
    std::array<std::byte, reset_token_size> token{};
    token.fill(std::byte{mark});
    const std::array<std::byte, 8> id{std::byte{mark}, std::byte{0xEE}};
    e.to_server(
        frames([&](writer& w) { write_new_connection_id(w, sequence, sequence, id, token); }));
    REQUIRE(e.h.server.state() == conn_state::established);
    CHECK(e.h.ep->consistent());
  };
  next(5, 0x55); // retires all that came before
  next(6, 0x66);
  const auto reset_with = [&](std::uint8_t mark) {
    std::vector<std::byte> d(60, std::byte{0x40});
    std::fill(d.end() - reset_token_size, d.end(), std::byte{mark});
    e.h.inject(dir::to_server, d);
  };
  reset_with(0x55); // retired
  CHECK(e.h.server.state() == conn_state::established);
  reset_with(0x66);
  CHECK(e.h.server.state() == conn_state::draining);
}

TEST_CASE("quic endpoint: a reset token refused because too many have it leaves the connection as "
          "it was") {
  namespace detail = vtr::quic::detail;
  established<> peer;
  detail::seat_owner& owner = (detail::seat_owner&)*peer.h.ep; // reaches the private base
  detail::seat many(peer.h.server);
  std::array<std::byte, reset_token_size> token{};
  token.fill(std::byte{0x77});
  for (unsigned i = 0; i < detail::seat_owner::max_same_token; ++i)
    REQUIRE(owner.add_name(many, detail::name_kind::reset_token, token) ==
            detail::seat_owner::answer::added);
  const std::array<std::byte, 8> id{std::byte{0x77}, std::byte{0xEE}};
  peer.to_server(frames([&](writer& w) { write_new_connection_id(w, 5, 5, id, token); }));
  CHECK(peer.h.server.state() == conn_state::established);
  for (unsigned i = 0; i < detail::seat_owner::max_same_token; ++i)
    owner.remove_name(many, detail::name_kind::reset_token, token);
  CHECK(peer.h.ep->consistent()); // which counts the names, and knows of the refusal
}

TEST_CASE("quic endpoint: without memory for more IDs a connection has fewer, and works; it has "
          "them when there is some again") {
  rig r;
  client_side a(1), b(2);
  r.client_cfg.active_connection_id_limit = 4; // so there is room for the second one's first
  REQUIRE(ids_of(r.come(a)) == 4);
  r.client_cfg.active_connection_id_limit = max_local_cids;
  connection* server = nullptr;
  {
    refuse_nth none(1, refuse_nth::every_later);
    server = &r.come(b);
    CHECK(none.refused() != 0);
  }
  CHECK(ids_of(*server) >= 1);
  CHECK(ids_of(*server) < max_local_cids);
  CHECK(r.ep->consistent());
  REQUIRE(b.conn.ping());
  auto d = r.next(b);
  std::array<std::byte, 1500> reply{};
  CHECK(r.ep->receive(d, b.at, r.now, reply).conn == server);
  CHECK_EQ(ids_of(*server), max_local_cids);
  CHECK(r.ep->consistent());
}

TEST_CASE("quic endpoint: an ID that another connection has is not given twice") {
  rig r(4);
  client_side a(1), b(2), c(3);
  connection& one = r.come(a);
  std::array<connection_id, max_local_cids + 1> ids;
  REQUIRE(one.routing_cids(ids) != 0);
  std::copy_n(ids[0].bytes().begin(), 4, r.entropy.same.emplace().begin());
  r.entropy.times = 3; // the first draws for the second connection
  connection& two = r.come(b);
  CHECK_EQ(r.entropy.times, 0);
  CHECK(&two != &one);
  CHECK(!two.owns_cid(ids[0].bytes()));
  CHECK(r.ep->consistent());
  // Entropy that never gives another: refused, not asked without end.
  two.reset();
  r.entropy.times = 1000;
  auto d = r.initial(c);
  std::array<std::byte, 1500> reply{};
  const auto got = r.ep->receive(d, c.at, r.now, reply);
  CHECK(got.conn == nullptr);
  CHECK(r.entropy.times > 900);
  CHECK(r.ep->consistent());
}

TEST_CASE("quic endpoint: a reset token that a client gives for many connections is kept for a few "
          "of them") {
  rig r;
  client_side a(1);
  (void)r.come(a);
  namespace detail = vtr::quic::detail;
  // As a connection sees it: only this cast reaches the private base.
  detail::seat_owner& owner = (detail::seat_owner&)*r.ep;
  detail::seat many(*r.first);
  const std::array<std::byte, 16> token{std::byte{1}};
  unsigned added = 0;
  for (int i = 0; i < 100; ++i)
    added += owner.add_name(many, detail::name_kind::reset_token, token) ==
             detail::seat_owner::answer::added;
  CHECK_EQ(added, detail::seat_owner::max_same_token);
  const std::array<std::byte, 16> other{std::byte{2}};
  CHECK(owner.add_name(many, detail::name_kind::reset_token, other) ==
        detail::seat_owner::answer::added);
  owner.remove_name(many, detail::name_kind::reset_token, other);
  for (unsigned i = 0; i < added; ++i)
    owner.remove_name(many, detail::name_kind::reset_token, token);
  CHECK(r.ep->consistent());
}

TEST_CASE("quic endpoint: a new endpoint takes over the connections of the old one") {
  rig r;
  client_side a(1), b(2);
  connection& server = r.come(a);
  std::array<std::byte, 1500> reply{};
  auto half = r.initial(b); // one whose handshake has only begun
  connection* const begun = r.ep->receive(half, b.at, r.now, reply).conn;
  REQUIRE(begun != nullptr);

  endpoint next(r.settings(), r.slots);
  CHECK(next.consistent());
  REQUIRE(a.conn.ping());
  auto d = r.next(a);
  auto lost = d;
  CHECK(next.receive(d, a.at, r.now, reply).conn == &server);
  auto repeated = half;
  CHECK(next.receive(repeated, b.at, r.now, reply).conn == begun); // by the client's own ID
  // The old one has nobody any more, and may end first or last.
  const auto old = r.ep->receive(lost, a.at, r.now, reply);
  CHECK(old.conn == nullptr);
  r.ep.reset();
  CHECK(next.consistent());
}

namespace {

struct counting_user final : connection_user {
  int told = 0;
  counting_user() noexcept
      : connection_user(
            [](connection_user& self) noexcept { ++static_cast<counting_user&>(self).told; }) {}
};

} // namespace

TEST_CASE("quic endpoint: a connection made anew or destroyed tells its user, once, and a close "
          "does not") {
  rig r;
  client_side a(1), b(2);
  connection& one = r.come(a);
  connection& two = r.come(b);
  CHECK(one.user() == nullptr);
  counting_user first, second;
  one.set_user(&first);
  two.set_user(&second);
  CHECK(one.user() == &first);
  std::array<std::byte, 1500> d{};
  one.close(0);
  REQUIRE(one.send(d, r.now).size != 0);
  CHECK_EQ(first.told, 0);
  one.reset();
  CHECK_EQ(first.told, 1);
  CHECK(one.user() == nullptr);
  one.reset(); // it has none any more
  CHECK_EQ(first.told, 1);
  CHECK_EQ(second.told, 0);
  r.second.reset(); // the connection itself
  CHECK_EQ(second.told, 1);
}

TEST_CASE("quic endpoint: how many connections it has, and the place of each") {
  rig r;
  client_side a(1), b(2);
  CHECK_EQ(r.ep->in_use(), 0u);
  std::array<std::byte, 1500> reply{};
  auto d = r.initial(a);
  REQUIRE(r.ep->receive(d, a.at, r.now, reply).accepted);
  CHECK_EQ(r.ep->in_use(), 1u); // in its handshake
  connection& other = r.come(b);
  CHECK_EQ(r.ep->in_use(), 2u);
  for (std::size_t i = 0; i < 2; ++i)
    CHECK_EQ(endpoint::slot_of(*r.slots[i]), i);
  other.reset();
  CHECK_EQ(r.ep->in_use(), 1u);
}

TEST_CASE("quic endpoint: its connections may end before it, and live on after it") {
  rig r;
  client_side a(1), b(2);
  connection& one = r.come(a);
  (void)r.come(b);
  REQUIRE(&one == &*r.first);
  r.second.reset(); // the connection itself
  std::array<std::byte, 1500> d{}, reply{};
  REQUIRE(a.conn.ping());
  std::size_t size = a.conn.send(d, r.now).size;
  CHECK(r.ep->receive(std::span(d).first(size), a.at, r.now, reply).conn == &one);
  r.ep.reset();
  REQUIRE(a.conn.ping());
  size = a.conn.send(d, r.now).size;
  REQUIRE(size != 0);
  const std::uint64_t before = one.statistics().packets_received;
  one.receive(std::span(d).first(size), a.at, 0, r.now);
  CHECK_EQ(one.statistics().packets_received, before + 1);
  one.close(0);
  CHECK(one.send(d, r.now).size != 0);
}
