// Several sends of the driver's on their way at once, each ended by the test when and how it
// likes: what is told, who has a turn, and where the buffers are (hall.hpp, held_send).
#include "hall.hpp"

#include <array>
#include <vector>

#include <vtr/sim/search.hpp>

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;

namespace {
using addresses = std::vector<const connection*>;
constexpr auto a_moment = time::microseconds(1);

// A server of `count`, all of which have one datagram to send, on their way now.
struct all_sending : hall {
  explicit all_sending(std::size_t count) : hall(count) {
    begin();
    log.told.clear();
    server_socket->sends.holding = true;
    for (const auto& g : guests)
      write_to(*g);
    serving->wake();
    run(a_moment);
    REQUIRE(server_socket->sends.held.size() == count);
  }
  held_sends& sends = server_socket->sends;
};

// A server with four datagrams of a stream for its first client, on their way now.
constexpr std::size_t of_four = 4;
struct four_of_one : hall {
  explicit four_of_one(std::size_t count) : hall(count, true) {
    begin();
    log.told.clear();
    server_socket->sends.holding = true;
    write_four();
    serving->wake(guests[0]->server);
    run(a_moment);
    REQUIRE(server_socket->sends.held.size() == of_four);
  }
  void write_four() {
    connection& c = guests[0]->server;
    const auto id = c.open_stream(stream_kind::uni);
    REQUIRE(id.has_value());
    const std::vector<std::byte> bytes(of_four * 1100);
    REQUIRE(c.write(*id, bytes, io::flush) == bytes.size());
  }
  held_sends& sends = server_socket->sends;
};

by_hand until_closed(hall& in, bool& closed) {
  try {
    co_await in.serving->serve(*in.ep, in.log, in.stop.token());
  } catch (const vtr::state_conflict&) {
    closed = true;
  }
}
} // namespace

TEST_CASE("quic together: datagrams of several connections are on their way at once, and each "
          "connection is told when its own has its answer, in any order") {
  all_sending h(4);
  const auto server = [&](std::size_t i) -> const connection* { return &h.guests[i]->server; };
  CHECK(h.log.told.empty());
  h.sends.end(3);
  CHECK(h.log.told == addresses{server(3)});
  h.sends.end(1);
  h.sends.end(0);
  CHECK(h.serving->sends_pending());
  h.sends.end(0);
  CHECK(!h.serving->sends_pending());
  CHECK(h.log.told == (addresses{server(3), server(1), server(0), server(2)}));
  CHECK(h.log.missed_some.empty());
  CHECK_EQ(h.log.turns.size(), 4u);
  CHECK(h.ep->consistent(true));
}

TEST_CASE("quic together: a turn of several datagrams is over with its last answer, and until then "
          "its connection has no other, while the others have") {
  four_of_one h(2);
  connection& c = h.guests[0]->server;
  connection& other = h.guests[1]->server;
  h.sends.end(3);
  h.sends.end(0);
  CHECK(h.log.told.empty());
  h.serving->wake(other);
  h.run(a_moment);
  CHECK_EQ(h.log.of(other), 1u);
  h.log.told.clear();
  h.serving->wake(c);
  h.run(a_moment);
  CHECK_EQ(h.log.of(c), 1u);
  h.sends.end(1);
  h.run(a_moment);
  CHECK_EQ(h.log.of(c), 1u);
  CHECK(h.log.told.empty());
  h.sends.end(0);
  h.run(a_moment);
  CHECK_EQ(h.log.of(c), 2u);
  CHECK(h.log.told == (addresses{&c, &c}));
}

TEST_CASE("quic together: a turn whose datagrams the socket takes at once is told of once, at its "
          "end") {
  hall h(1, true);
  h.begin();
  h.log.told.clear();
  connection& c = h.guests[0]->server;
  const auto id = c.open_stream(stream_kind::uni);
  REQUIRE(id.has_value());
  const std::vector<std::byte> bytes(of_four * 1100);
  REQUIRE(c.write(*id, bytes, io::flush) == bytes.size());
  const std::uint64_t before = h.stats.datagrams_out;
  std::uint64_t when_told = 0;
  h.log.on_told = [&] { when_told = h.stats.datagrams_out; };
  h.serving->wake(c);
  h.run(a_moment);
  CHECK_EQ(when_told, before + of_four);
  CHECK(h.log.told == addresses{&c});
}

TEST_CASE("quic together: what the client never acknowledges is sent again in time, though the "
          "driver waited already when the socket had taken it") {
  all_sending h(1);
  h.sends.end(0);
  h.run(time::seconds(2));
  CHECK_EQ(h.sends.held.size(), 1u); // the probe
}

TEST_CASE("quic together: a socket without room for one of several is asked again after a while, "
          "and one that refuses it for good is not") {
  for (const bool for_good : {false, true}) {
    four_of_one h(1);
    connection& c = h.guests[0]->server;
    h.sends.end(1, for_good ? io::error::network_unreachable : io::error::no_buffer_space);
    while (!h.sends.held.empty()) {
      CHECK(h.log.told.empty());
      h.sends.end(0);
    }
    CHECK(h.log.missed_some == addresses{&c});
    CHECK(h.log.told == addresses{&c});
    h.run(time::microseconds(900));
    CHECK_EQ(h.log.turns.size(), 1u);
    h.run(time::microseconds(200));
    CHECK_EQ(h.log.turns.size(), for_good ? 1u : 2u);
    CHECK(h.ep->consistent(true));
  }
}

TEST_CASE("quic together: a socket that never has room is asked each 16 ms at most") {
  hall h(1);
  h.begin();
  held_sends& sends = h.server_socket->sends;
  sends.holding = true;
  h.guests[0]->server.close(7);
  h.serving->wake(h.guests[0]->server);
  for (int i = 0; i < 1000; ++i) {
    h.run(time::microseconds(100));
    while (!sends.held.empty())
      sends.end(0, io::error::no_buffer_space);
  }
  CHECK(h.log.turns.size() >= 5u);
  CHECK(h.log.turns.size() <= 12u); // after 1, 2, 4 and 8 ms, and then each 16
}

TEST_CASE("quic together: when all places are taken the driver goes on with the first that is "
          "free") {
  constexpr std::size_t places = 16;
  fixed_buffer_pool<2048, 64> many; // more than places, or they would be what is missing
  hall h(places + 4);
  h.serving.emplace(*h.server_socket, h.ex, many, h.stats, h.frames);
  h.begin();
  held_sends& sends = h.server_socket->sends;
  sends.holding = true;
  for (const auto& g : h.guests)
    hall::write_to(*g);
  h.serving->wake();
  h.run(a_moment);
  REQUIRE(sends.held.size() == places);
  for (std::size_t i = 0; i < 4; ++i) {
    sends.end(5);
    h.run(a_moment);
    CHECK_EQ(sends.held.size(), places);
  }
  while (!sends.held.empty())
    sends.end(0);
  h.run(a_moment);
  CHECK_EQ(h.log.turns.size(), places + 4);
  CHECK_EQ(h.stats.no_buffer, 0u);
}

TEST_CASE("quic together: who finds no buffer takes the one that a send gives back, at once") {
  hall h(12); // the pool has 8
  h.begin();
  held_sends& sends = h.server_socket->sends;
  sends.holding = true;
  for (const auto& g : h.guests)
    hall::write_to(*g);
  h.serving->wake();
  h.run(a_moment);
  const std::size_t lent = sends.held.size();
  CHECK(lent >= 6u);
  CHECK(lent < 8u);
  for (std::size_t begun = lent; begun < 12; ++begun) {
    sends.end(0);
    h.run(a_moment);
    CHECK_EQ(sends.held.size(), lent);
  }
  while (!sends.held.empty())
    sends.end(0);
  CHECK_EQ(h.stats.no_buffer, 0u);
}

TEST_CASE("quic together: with datagrams on their way a card without room is asked again after a "
          "while, though none of them ends, and what comes is read meanwhile") {
  four_of_one h(2);
  connection& second = h.guests[1]->server;
  h.log.turns.clear();
  h.server_socket->room = false;
  hall::write_to(*h.guests[1]);
  h.serving->wake(second);
  h.run(a_moment);
  CHECK_EQ(h.log.of(second), 1u);
  CHECK_EQ(h.stats.no_buffer, 1u);
  CHECK_EQ(h.sends.held.size(), of_four); // none was made, and none waited for
  const std::uint64_t heard = h.stats.datagrams_in;
  h.say(*h.guests[0]);
  h.run(a_moment);
  CHECK_EQ(h.stats.datagrams_in, heard + 1);
  h.server_socket->room = true;
  h.run(time::milliseconds(2)); // what came had it asked once more, so the pause has doubled
  CHECK_EQ(h.sends.held.size(), of_four + 1);
  while (!h.sends.held.empty())
    h.sends.end(0);
  CHECK(h.ep->consistent(true));
}

TEST_CASE("quic together: what comes while no buffer is left but those of the sends is read when "
          "one has ended, and not thrown away") {
  hall h(6);
  h.begin();
  held_sends& sends = h.server_socket->sends;
  sends.holding = true;
  for (std::size_t i = 0; i < 4; ++i) {
    hall::write_to(*h.guests[i]);
    h.serving->wake(h.guests[i]->server);
  }
  h.run(a_moment);
  REQUIRE(sends.held.size() == 4);
  // The pool has another user, which takes the others behind a turn that sends nothing.
  std::vector<vtr::lease> taken;
  h.log.on_told = [&] {
    for (vtr::lease next; !(next = h.pool.try_acquire()).empty();)
      taken.push_back(std::move(next));
  };
  h.serving->wake(h.guests[4]->server);
  h.run(a_moment);
  h.log.on_told = {};
  REQUIRE(taken.size() == 3);
  h.log.turns.clear();
  guest& late = *h.guests[5];
  h.say(late);
  h.run(a_moment);
  CHECK_EQ(h.log.of(late.server), 0u);
  sends.end(0);
  h.run(a_moment);
  CHECK_EQ(h.log.of(late.server), 1u);
  CHECK_EQ(h.stats.no_buffer, 0u);
}

TEST_CASE("quic together: a turn that ends with the last buffer on its way loses nothing that "
          "comes") {
  fixed_buffer_pool<2048, 12> few;
  hall h(2, true);
  h.serving.emplace(*h.server_socket, h.ex, few, h.stats, h.frames);
  h.begin();
  connection& c = h.guests[0]->server;
  const auto id = c.open_stream(stream_kind::uni);
  REQUIRE(id.has_value());
  const std::vector<std::byte> bytes(80 * 1100); // more than a turn has datagrams
  held_sends& sends = h.server_socket->sends;
  sends.holding = true;
  REQUIRE(c.write(*id, bytes, io::flush) != 0);
  h.serving->wake(c);
  h.run(a_moment);
  REQUIRE(!sends.held.empty());
  h.say(*h.guests[1]);
  for (int i = 0; i < 400 && !sends.held.empty(); ++i) {
    sends.end(0);
    h.run(a_moment);
  }
  CHECK_EQ(h.log.of(h.guests[1]->server), 1u);
  CHECK_EQ(h.stats.no_buffer, 0u);
}

TEST_CASE(
    "quic together: a server that has nothing on its way holds no buffer for it, and has made "
    "no place before it needed one") {
  hall h(6);
  h.begin();
  const auto free = [&] {
    std::vector<vtr::lease> all;
    for (vtr::lease next; !(next = h.pool.try_acquire()).empty();)
      all.push_back(std::move(next));
    return all.size();
  };
  const std::size_t quiet = free();
  CHECK_EQ(quiet, 6u); // one is for what comes, one in reserve
  const unsigned made = h.frames.given;
  held_sends& sends = h.server_socket->sends;
  sends.holding = true;
  for (std::size_t i = 0; i < 4; ++i)
    hall::write_to(*h.guests[i]);
  h.serving->wake();
  h.run(a_moment);
  REQUIRE(sends.held.size() == 4);
  CHECK_EQ(free(), quiet - 4);
  while (!sends.held.empty())
    sends.end(0);
  h.run(a_moment);
  CHECK_EQ(free(), quiet);
  CHECK(h.frames.given <= made + 4);
}

TEST_CASE("quic together: the answer for a connection that has gone, or whose slot has a new "
          "client, is nobody's") {
  for (const std::optional<io::error> why :
       {std::optional<io::error>{}, std::optional(io::error::no_buffer_space)}) {
    all_sending h(3);
    // The first has gone with its memory.
    h.slots[0] = nullptr;
    h.guests[0].reset();
    // The second's slot has a new client.
    connection& again = h.guests[1]->server;
    again.reset();
    guest next; // of its client only
    REQUIRE(next.client.connect(h.cfg, next.client_tls, to_path(h.server_at), h.world.now()));
    std::array<std::byte, 1500> d{}, reply{};
    const std::size_t size = next.client.send(d, h.world.now()).size;
    (void)h.ep->receive(std::span(d).first(size), to_path(h.client_at), h.world.now(), reply);
    REQUIRE(again.state() == conn_state::handshaking);
    h.sends.end(0, why);
    CHECK(h.log.told.empty());
    CHECK_EQ(h.log.all_ended, 0u);
    h.sends.end(1);
    CHECK(h.log.told == addresses{&h.guests[2]->server});
    CHECK_EQ(h.log.all_ended, 0u);
    h.sends.end(0, why); // the last of all, and nobody's
    CHECK_EQ(h.log.told.size(), 1u);
    CHECK(h.log.missed_some.empty());
    CHECK_EQ(h.log.all_ended, 1u);
    CHECK(h.ep->consistent());
    h.stop.request_cancel();
    h.run(time::milliseconds(20));
    CHECK(h.ended);
  }
}

TEST_CASE(
    "quic together: a connection may go with its memory while it waits for its own answer and "
    "for its next turn") {
  all_sending h(2);
  h.serving->wake(h.guests[0]->server);
  h.run(a_moment);
  h.slots[0] = nullptr;
  h.guests[0].reset();
  h.sends.end(0);
  h.run(a_moment);
  CHECK(h.log.told.empty());
  CHECK_EQ(h.log.turns.size(), 2u);
  h.sends.end(0);
  h.run(a_moment);
  CHECK(h.log.told == addresses{&h.guests[1]->server});
  CHECK(h.ep->consistent(true));
}

TEST_CASE("quic together: a stop asks for the datagrams on their way, and the server ends with the "
          "last answer") {
  all_sending h(3);
  h.serving->wake(h.guests[0]->server); // it waits for its answer, and gets no turn after the stop
  h.run(a_moment);
  h.stop.request_cancel();
  h.run(a_moment);
  CHECK(!h.ended);
  REQUIRE(h.sends.held.size() == 3);
  for (const held_send* const each : h.sends.held)
    CHECK(each->stop.requested());
  h.sends.end(1, io::error::canceled);
  h.sends.end(0);
  h.run(a_moment);
  CHECK(!h.ended);
  CHECK_EQ(h.log.turns.size(), 3u);
  h.sends.end(0, io::error::canceled);
  h.run(a_moment);
  CHECK(h.ended);
  CHECK_EQ(h.log.told.size(), 3u);
}

TEST_CASE("quic together: a server that is destroyed with sends on their way leaves their buffers "
          "to the system, and the next one goes on") {
  hall h(5);
  held_sends& sends = h.server_socket->sends;
  const by_hand one = serve_by_hand(h);
  h.run(time::milliseconds(1));
  sends.holding = true;
  for (const auto& g : h.guests)
    hall::write_to(*g);
  h.serving->wake();
  h.run(a_moment);
  REQUIRE(sends.held.size() == 5);
  one.frame.destroy();
  CHECK(sends.held.empty());
  CHECK_EQ(sends.with_it.size(), 5u);
  CHECK(!h.serving->sends_pending());
  sends.holding = false;
  const by_hand next = serve_by_hand(h);
  h.run(time::milliseconds(1));
  sends.with_it.clear();
  for (const auto& g : h.guests)
    hall::write_to(*g);
  const std::uint64_t before = h.stats.datagrams_out;
  h.serving->wake();
  h.run(time::milliseconds(1));
  CHECK_EQ(h.stats.datagrams_out, before + 5);
  next.frame.destroy();
  h.run(time::milliseconds(1));
}

TEST_CASE("quic together: without memory for a place each datagram is sent and waited for") {
  hall h(2);
  h.begin();
  h.log.told.clear();
  h.frames.none = true;
  held_sends& sends = h.server_socket->sends;
  sends.holding = true;
  for (const auto& g : h.guests)
    hall::write_to(*g);
  h.serving->wake();
  h.run(a_moment);
  REQUIRE(sends.held.size() == 1);
  sends.end(0, io::error::network_unreachable);
  h.run(a_moment);
  REQUIRE(sends.held.size() == 1);
  sends.end(0);
  h.run(a_moment);
  CHECK(sends.held.empty());
  CHECK_EQ(h.log.missed_some.size(), 1u);
  CHECK_EQ(h.log.told.size(), 2u);
}

TEST_CASE("quic together: a datagram that is too large for the link is a lost one, also where the "
          "socket throws it, and the server goes on") {
  hall h(2);
  h.begin();
  h.log.told.clear();
  held_sends& sends = h.server_socket->sends;
  sends.holding = true;
  for (const auto& g : h.guests)
    hall::write_to(*g);
  h.serving->wake();
  h.run(a_moment);
  REQUIRE(sends.held.size() == 2);
  const std::uint64_t errors = h.stats.socket_errors;
  sends.end(0, io::error::message_too_long, true); // a link of 1,400 octets, and a probe of 1,444
  h.run(a_moment);
  CHECK_EQ(h.stats.socket_errors, errors + 1);
  CHECK_EQ(h.log.missed_some.size(), 1u);
  sends.end(0);
  h.run(a_moment);
  CHECK_EQ(h.log.told.size(), 2u);
  // And the next one goes.
  hall::write_to(*h.guests[0]);
  h.serving->wake();
  h.run(a_moment);
  REQUIRE(sends.held.size() == 1);
  sends.end(0);
  h.run(a_moment);
}

TEST_CASE("quic together: what a send throws ends the server, which leaves the others' buffers to "
          "the system or waits for them") {
  hall h(3);
  bool closed = false;
  const by_hand one = until_closed(h, closed);
  h.run(time::milliseconds(1));
  held_sends& sends = h.server_socket->sends;
  sends.holding = true;
  for (const auto& g : h.guests)
    hall::write_to(*g);
  h.serving->wake();
  h.run(a_moment);
  REQUIRE(sends.held.size() == 3);
  sends.end(1, {}, true);
  h.run(a_moment);
  while (!sends.held.empty())
    sends.end(0);
  h.run(a_moment);
  CHECK(closed);
  one.frame.destroy();
}

namespace {
// Clients that are sent bytes again and again, over a socket that answers in any order, after any
// time, and now and then with a refusal. Each has all its bytes in the end, and each turn that
// the driver gave is told of once. It forgives nothing but time. (400 seeds passed once.)
void any_order(sim::trial& t) {
  auto& dice = t.dice();
  constexpr std::size_t count = 5;
  hall h(count, true);
  h.begin();
  held_sends& sends = h.server_socket->sends;
  h.log.told.clear();
  sends.holding = true;
  std::array<stream_id, count> id{};
  std::array<std::size_t, count> written{}, got{};
  for (std::size_t i = 0; i < count; ++i)
    id[i] = *h.guests[i]->server.open_stream(stream_kind::uni);
  std::vector<std::byte> in(65536);
  const std::uint64_t refusals = dice.below(3);
  const auto read = [&] {
    std::array<std::byte, 1500> d{};
    std::array<io::waiting_datagram<io::ipv4_endpoint>, 1> came{{{.room = d}}};
    while (h.client_socket->receive_waiting(came) == 1)
      for (std::size_t i = 0; i < count; ++i) { // whose ID it has takes it
        std::array<std::byte, 1500> copy = d;
        h.guests[i]->client.receive(std::span(copy).first(came[0].size), to_path(h.server_at), 0,
                                    h.world.now());
      }
    for (std::size_t i = 0; i < count; ++i) {
      connection& client = h.guests[i]->client;
      bool fin = false;
      got[i] += client.read(id[i], in, fin).value_or(0);
      client.on_timeout(h.world.now());
      h.post(client);
    }
  };
  for (int step = 0; step < 300; ++step) {
    const std::size_t i = dice.below(count);
    if (dice.chance(0.4)) {
      const std::vector<std::byte> bytes(1 + dice.below(6000));
      written[i] += h.guests[i]->server.write(id[i], bytes, io::flush).value_or(0);
      h.serving->wake(h.guests[i]->server);
    }
    for (std::uint64_t n = dice.below(6); n > 0 && !sends.held.empty(); --n) {
      std::optional<io::error> why;
      if (dice.below(10) < refusals)
        why = dice.chance(0.5) ? io::error::no_buffer_space : io::error::network_unreachable;
      sends.end(dice.below(sends.held.size()), why);
    }
    t.must(h.log.told.size() <= h.log.turns.size(), "nobody is told of a turn that was not");
    h.run(time::microseconds(static_cast<std::int64_t>(dice.below(3000))));
    read();
  }
  sends.holding = false;
  while (!sends.held.empty())
    sends.end(dice.below(sends.held.size()));
  for (int i = 0; i < 400 && got != written; ++i) {
    h.run(time::milliseconds(20));
    read();
  }
  t.must(got == written, "all bytes arrive");
  t.must(h.log.told.size() == h.log.turns.size(), "each turn is told of once: {} of {}",
         h.log.told.size(), h.log.turns.size());
  t.must(h.ep->consistent(true), "the endpoint's lists say what the connections do");
}
} // namespace

TEST_CASE("quic together: with answers in any order and refusals between them every byte arrives, "
          "and each turn is told of once") {
  CHECK(sim::search(25, any_order));
}
