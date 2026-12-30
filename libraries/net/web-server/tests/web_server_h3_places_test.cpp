// The places of the connections over QUIC (vtr/web/detail/quic_places.hpp) with an endpoint and
// no network: they come with the clients, go when many are free, and a refused block costs the
// clients of that moment and no later one.
#include "quic_crowd.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <vector>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/detail/quic_places.hpp>

using namespace lamp_house;
using refused_frames::refuse_nth;
using web::detail::quic_places;

namespace {

struct door {
  random::seeded_source entropy{5};
  crypto::hmac_drbg drbg =
      *crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  quic_caller::no_clock clock;
  web::detail::own_identity who;
  static constexpr std::string_view versions[] = {"h3"};
  std::optional<quic_places::session::config> tls;
  paged_buffer_pool<> rings{8192};
  paged_buffer_pool<> handshakes{static_cast<std::uint32_t>(quic::handshake_memory(4096))};
  quic::connection_pools pools{rings, handshakes};
  web::detail::serving all;
  std::optional<quic_places> places;
  std::optional<quic::endpoint> ep;
  quic_crowd crowd{{}};
  std::vector<std::unique_ptr<quic_guest>> guests;
  time::instant now{1'000'000'000};
  std::array<std::byte, 32> key{};
  std::array<std::byte, 1500> reply{};
  std::vector<std::vector<std::byte>> sent;
  std::size_t came = 0; // of `sent`

  explicit door(unsigned most = web::no_limit, web::detail::server_of_all* of_all = nullptr)
      : all({.connections = most}, {}, nullptr) {
    who.make({}, random::entropy_ref(entropy));
    tls.emplace(quic_places::session::config{.random = drbg,
                                             .clock = tls::clock_ref(clock),
                                             .certificates = who.chain(),
                                             .key = who.key(),
                                             .alpn = versions});
    places.emplace(*tls, pools, all, most, of_all);
    quic::config with{.entropy = random::entropy_ref(entropy), .static_key = key};
    with.max_streams_bidi = quic_places::most_requests;
    ep.emplace(quic::endpoint_config{.connection = with, .tls = places->factory()},
               places->slots());
    places->serves(*ep);
  }
  // One more client's first datagram, which has yet to come.
  void sends() {
    std::vector<std::byte> out(1500);
    guests.push_back(std::make_unique<quic_guest>(crowd));
    out.resize(guests.back()->begin(out, now, {here, 443}));
    sent.push_back(std::move(out));
  }
  quic::endpoint::outcome comes() {
    if (came == sent.size())
      sends();
    std::vector<std::byte>& next = sent[came++];
    const io::ipv6_endpoint from(here, static_cast<std::uint16_t>(came));
    return ep->receive(next, quic::to_path(from), now, reply);
  }
  // The next client, which proves its address when it is asked to. Its datagrams are sent before.
  struct prover {
    quic_guest* it;
    std::vector<std::byte> again;
  };
  prover asked_for_a_proof() {
    ep->require_retry(true);
    const auto asked = comes();
    ep->require_retry(false);
    REQUIRE(!asked.accepted);
    REQUIRE(asked.reply != 0);
    prover out{guests[came - 1].get(), std::vector<std::byte>(1500)};
    quic::connection& conn = out.it->connection();
    conn.receive(std::span(reply).first(asked.reply), quic::to_path({here, 443}), 0, now);
    out.again.resize(conn.send(out.again, now).size);
    REQUIRE(!out.again.empty());
    return out;
  }
  quic::endpoint::outcome comes_again(prover& one) { // the one that was asked last
    const io::ipv6_endpoint from(here, static_cast<std::uint16_t>(came));
    return ep->receive(one.again, quic::to_path(from), now, reply);
  }
  void all_leave() {
    while (ep->drop_unproven(now, reply).conn != nullptr) {
    }
  }
  [[nodiscard]] std::size_t there() const {
    return static_cast<std::size_t>(
        std::ranges::count_if(places->slots(), [](const auto* one) { return one != nullptr; }));
  }
};

} // namespace

TEST_CASE("web server h3 places: they come before they are needed, and go when many are free") {
  door at;
  CHECK_EQ(at.there(), 1u);
  for (int i = 0; i < 200; ++i)
    REQUIRE(at.comes().accepted);
  CHECK_EQ(at.places->open(), 200u);
  const std::size_t most = at.there();
  CHECK(most > 200u);
  CHECK(most <= 200u + quic_places::few + quic_places::at_a_time);
  CHECK(at.ep->consistent());
  at.all_leave();
  CHECK_EQ(at.places->open(), 0u);
  for (int i = 0; i < 60; ++i) {
    REQUIRE(at.comes().accepted);
    at.all_leave();
    REQUIRE(at.ep->consistent());
  }
  CHECK_EQ(at.there(), quic_places::kept_free);
  // The numbers of those that went are used again.
  const std::size_t numbers = at.places->slots().size();
  for (int i = 0; i < 200; ++i)
    REQUIRE(at.comes().accepted);
  CHECK_EQ(at.places->slots().size(), numbers);
  CHECK(at.ep->consistent());
}

TEST_CASE("web server h3 places: the table of them moves when it is full") {
  door at;
  for (int i = 0; i < 700; ++i) {
    // Each new client comes to a connection of its own, though nobody proves an address.
    at.ep->require_retry(false);
    REQUIRE(at.comes().accepted);
  }
  CHECK(at.there() > 512u);
  CHECK(at.ep->consistent());
}

TEST_CASE("web server h3 places: 256 that proved nothing, and the next one is asked to") {
  door at;
  std::size_t in = 0;
  for (int i = 0; i < 400; ++i)
    in += at.comes().accepted ? 1 : 0;
  CHECK_EQ(in, quic_places::most_unproven);
  CHECK_EQ(at.ep->statistics().retries, 400u - quic_places::most_unproven);
  CHECK_EQ(at.ep->statistics().refused, 0u);
}

TEST_CASE("web server h3 places: the limit counts those over TCP, and grows no memory") {
  door at(10);
  at.all.connections = 7;
  for (int i = 0; i < 100; ++i)
    (void)at.comes();
  CHECK_EQ(at.places->open(), 3u);
  CHECK_EQ(at.ep->in_use(), 3u);
  CHECK(at.there() <= 3u + quic_places::few + quic_places::at_a_time);
  CHECK_EQ(at.places->short_at(), 0u);
}

TEST_CASE(
    "web server h3 places: whoever proves its address ends nobody at a limit that others fill") {
  constexpr unsigned most = 300, slow = 30;
  for (const bool full : {true, false}) { // by the clients of other cores, but for one place
    web::detail::server_of_all of_all(2);
    door at(most, &of_all);
    for (unsigned i = 0; i < slow; ++i)
      REQUIRE(at.comes().accepted);
    at.now += time::milliseconds(600);
    for (unsigned i = full ? 0 : 1; i < most; ++i)
      REQUIRE(of_all.takes_connection(most));
    auto knocks = at.asked_for_a_proof();
    const auto got = at.comes_again(knocks);
    CHECK_EQ(got.accepted, !full);
    CHECK_EQ(at.places->unproven(), full ? slow : 0u);
    CHECK_EQ(at.ep->statistics().evicted, full ? 0u : slow);
    CHECK_EQ(at.ep->statistics().refused, full ? 1u : 0u);
    CHECK(at.ep->consistent());
    of_all.gives_connections(full ? most : most - 1);
  }
}

TEST_CASE(
    "web server h3 places: without memory one handshake is enough for who proves its address") {
  door at;
  for (int i = 0; i < 40; ++i)
    REQUIRE(at.comes().accepted);
  for (int i = 0; i < 100; ++i) // the clients take memory too
    at.sends();
  std::size_t in = 40;
  std::optional<quic::endpoint::outcome> got;
  {
    std::optional<refuse_nth> refusal(std::in_place, 1, refuse_nth::every_later);
    while (at.comes().accepted)
      ++in;
    refusal.reset();
    at.now += time::milliseconds(600);
    auto knocks = at.asked_for_a_proof();
    refusal.emplace(1, refuse_nth::every_later);
    got = at.comes_again(knocks);
  }
  CHECK(in < 140u);
  CHECK(got->accepted);
  CHECK(got->evicted.host_len != 0);
  CHECK_EQ(at.ep->statistics().evicted, 1u);
  CHECK_EQ(at.places->unproven(), in - 1);
  CHECK(at.ep->consistent());
}

TEST_CASE("web server h3 places: when a block is refused, later clients come in all the same") {
  for (std::size_t n = 1; n < 200; ++n) {
    door at;
    std::size_t in = 0;
    bool reached = false;
    for (int i = 0; i < 30; ++i)
      at.sends(); // before it, for the clients take memory too
    {
      const refuse_nth refusal(n);
      for (int i = 0; i < 30; ++i)
        in += at.comes().accepted ? 1 : 0;
      reached = refusal.refused() != 0;
    }
    REQUIRE(at.ep->consistent());
    CHECK(in >= 29u);
    REQUIRE(at.comes().accepted);
    if (!reached) {
      CHECK(n > 10u);
      return;
    }
  }
  CHECK(false); // some n is more than all blocks
}

TEST_CASE("web server h3 places: want of memory is known also where the limit was reached") {
  door at(60);
  std::size_t in = 0;
  for (int i = 0; i < 10; ++i)
    in += at.comes().accepted ? 1 : 0;
  for (int i = 0; i < 40; ++i)
    at.sends();
  {
    const refuse_nth refusal(1, refuse_nth::every_later);
    for (int i = 0; i < 40; ++i)
      in += at.comes().accepted ? 1 : 0;
  }
  REQUIRE(in >= 10u);
  REQUIRE(in < 50u);
  for (int i = 0; i < 80; ++i)
    (void)at.comes();
  CHECK_EQ(at.places->open(), 60u);
  // Of the time when memory was missing, not of the crowd that there was later.
  CHECK_EQ(at.places->short_at(), in);
}

TEST_CASE("web server h3 places: without memory those there stay, and it is known how many") {
  door at;
  for (int i = 0; i < 20; ++i)
    REQUIRE(at.comes().accepted);
  std::size_t more = 0;
  for (int i = 0; i < 30; ++i)
    at.sends();
  {
    const refuse_nth refusal(1, refuse_nth::every_later);
    for (int i = 0; i < 30; ++i)
      more += at.comes().accepted ? 1 : 0;
  }
  CHECK(more < 30u);
  CHECK_EQ(at.places->open(), 20u + more);
  CHECK_EQ(at.places->short_at(), 20u + more);
  CHECK(at.ep->consistent());
  // There is memory again, and nobody has left.
  for (int i = 0; i < 20; ++i)
    CHECK(at.comes().accepted);
  CHECK_EQ(at.places->open(), 40u + more);
}
