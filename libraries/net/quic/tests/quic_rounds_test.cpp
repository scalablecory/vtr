// Connections that wait for a round of the ready tasks (a handler's `gathers`) beside others: the
// driver lets the tasks run only when nobody has a turn to come and nothing has come.
//
// Built for each kind of socket (hall.hpp): quic_rounds_test, quic_rounds_together_test, and
// quic_rounds_plain_test without a backlog, where the wait for a datagram is the round.
#include "hall.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;

namespace {
constexpr bool keeps_backlog = TURNS_WITHOUT_BACKLOG == 0;

// The first `gathering` connections wait for a round after each of their turns.
struct gathering_log : turn_log {
  hall* in = nullptr;
  std::size_t gathering = 0;
  bool gathers(connection& c) noexcept {
    for (std::size_t i = 0; i < gathering; ++i)
      if (&in->guests[i]->server == &c)
        return true;
    return false;
  }
};

// A server of `count`, and a task that counts the rounds of the ready tasks once `counting`.
struct gathering_hall : hall {
  explicit gathering_hall(std::size_t count) : hall(count) {
    noted.in = this;
    REQUIRE(ex.spawn(serve_noted(*this)));
    run(time::milliseconds(1));
    noted.turns.clear();
  }
  ~gathering_hall() { counting = false; }
  static task<void> serve_noted(gathering_hall& h) {
    co_await h.serving->serve(*h.ep, h.noted, h.stop.token());
  }
  static task<void> count(gathering_hall& h) {
    for (; h.counting; ++h.rounds)
      co_await h.ex.yield();
  }
  // The first `many` gather from now on, for ever, while the task counts.
  void gather(std::size_t many) {
    noted.gathering = many;
    counting = true;
    REQUIRE(ex.spawn(count(*this)));
    for (std::size_t i = 0; i < many; ++i)
      serving->wake(guests[i]->server);
    REQUIRE(pass(10));
    noted.turns.clear();
  }
  // So many rounds.
  bool pass(unsigned more) {
    const unsigned end = rounds + more;
    return run_until([&] { return rounds >= end; }, time::seconds(1));
  }
  // One datagram of each from `first` on has come, and its connection its turn. Returns how many
  // rounds that took.
  unsigned all_speak(std::size_t first) {
    for (std::size_t i = first; i < guests.size(); ++i)
      say(*guests[i]);
    const unsigned before = rounds;
    REQUIRE(run_until(
        [&] {
          return std::ranges::all_of(guests.begin() + static_cast<std::ptrdiff_t>(first),
                                     guests.end(),
                                     [&](const auto& g) { return noted.of(g->server) != 0; });
        },
        time::seconds(1)));
    return rounds - before;
  }
  gathering_log noted;
  bool counting = false;
  unsigned rounds = 0;
};
} // namespace

TEST_CASE("quic rounds: a connection that gathers has one turn for each round") {
  gathering_hall h(3);
  h.gather(1);
  REQUIRE(h.pass(300)); // (more than an octet counts)
  const std::size_t turns = h.noted.of(h.guests[0]->server);
  CHECK(turns >= 145u); // without a backlog a round is a wait, whose end is a task's turn too
  CHECK(turns <= 301u);
  CHECK_EQ(h.noted.turns.size(), turns);
  CHECK(h.ep->consistent());
}

TEST_CASE("quic rounds: what has come is read before the tasks run for who gathers") {
  for (const std::size_t gathering : {std::size_t{1}, std::size_t{3}}) {
    gathering_hall h(gathering + 40);
    const unsigned alone = h.all_speak(gathering);
    CHECK_EQ(alone, 0u); // nobody counts yet
    h.noted.turns.clear();
    h.run(time::milliseconds(30)); // the delayed acknowledgments
    h.gather(gathering);
    const unsigned took = h.all_speak(gathering);
    if (keeps_backlog)
      CHECK(took <= 8u); // the way here, and a pass for each 16 datagrams
    else
      CHECK(took <= 90u); // as many waits as datagrams, two passes each
    // And who gathers had its rounds between the first of them and the last.
    const auto other = [&](const connection* c) {
      return std::none_of(h.guests.begin(), h.guests.begin() + static_cast<int>(gathering),
                          [&](const auto& g) { return &g->server == c; });
    };
    const auto& turns = h.noted.turns;
    const auto first = std::ranges::find_if(turns, other);
    for (std::size_t i = 0; i < gathering; ++i)
      CHECK(std::count(first, turns.end(), &h.guests[i]->server) >= 2);
  }
}

TEST_CASE("quic rounds: who is ready has its turn before the round, wherever it stands in the "
          "line") {
  gathering_hall h(3);
  h.gather(2);
  const connection* const second = &h.guests[1]->server;
  connection& third = h.guests[2]->server;
  unsigned woken = 0, ran = 0;
  h.noted.on_turn = [&](connection& c) {
    if (&c == second && woken == 0) { // behind the first, which gathers already
      woken = h.rounds;
      h.serving->wake(third);
    }
    if (&c == &third)
      ran = h.rounds;
  };
  REQUIRE(h.pass(10));
  REQUIRE(woken != 0);
  CHECK_EQ(ran, woken);
}

TEST_CASE("quic rounds: a connection that gathers and whose card has no room waits for that by "
          "time, and has no turn for each round") {
  gathering_hall h(1);
  h.gather(1);
  h.server_socket->room = false;
  hall::write_to(*h.guests[0]);
  h.serving->wake(h.guests[0]->server);
  const std::uint64_t sent = h.stats.datagrams_out;
  REQUIRE(h.pass(300)); // time stands still while the task counts
  CHECK(h.noted.turns.size() >= 1u);
  CHECK(h.noted.turns.size() <= 2u);
  CHECK_EQ(h.stats.datagrams_out, sent);
  h.counting = false;
  h.noted.gathering = 0;
  h.server_socket->room = true;
  CHECK(h.run_until([&] { return h.stats.datagrams_out > sent; }, time::milliseconds(20)));
  CHECK(h.ep->consistent());
}

#if TURNS_TOGETHER
TEST_CASE("quic rounds: who is ready has its turn while the datagrams of one that gathers are on "
          "their way") {
  gathering_hall h(2);
  h.gather(1);
  held_sends& sends = h.server_socket->sends;
  sends.holding = true;
  hall::write_to(*h.guests[0]);
  REQUIRE(h.pass(10));
  REQUIRE(sends.held.size() == 1);
  const std::size_t turns = h.noted.of(h.guests[0]->server);
  hall::write_to(*h.guests[1]);
  h.serving->wake(h.guests[1]->server);
  REQUIRE(h.pass(4));
  CHECK_EQ(h.noted.of(h.guests[1]->server), 1u);
  CHECK_EQ(sends.held.size(), 2u);
  CHECK_EQ(h.noted.of(h.guests[0]->server), turns); // its last one is not over
  h.say(*h.guests[1]);
  REQUIRE(h.pass(10));
  CHECK_EQ(h.stats.no_buffer, 0u);
  sends.holding = false;
  sends.end(0);
  REQUIRE(h.pass(10));
  CHECK(h.noted.of(h.guests[0]->server) > turns);
  sends.end(0);
  REQUIRE(h.pass(4));
  CHECK_EQ(h.noted.of(h.guests[1]->server), 2u); // for what it said meanwhile
}
#endif

TEST_CASE("quic rounds: a connection that gathers may end, and its slot go, before the round is "
          "over") {
  gathering_hall h(3);
  h.gather(2);
  h.slots[0] = nullptr;
  h.guests[0].reset();
  h.noted.gathering = 0; // (it looks at the guests)
  REQUIRE(h.pass(10));
  CHECK(h.ep->consistent());
  h.noted.turns.clear();
  REQUIRE(h.pass(10));
  CHECK(h.noted.turns.empty());
}
