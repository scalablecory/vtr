// detail::asking by itself: whom it asks and when, what it believes, and what its answer says.
#include <functional>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/ntp/detail/asking.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using namespace vtr::literals;
using ntp::answer;
using ntp::ask_error;
using ntp::ask_options;
using ntp::leap_second;
using ntp::packet;
using ntp::timestamp;
using ntp::detail::asking;
using order = asking::order;

namespace {

constexpr auto six_a = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1);
constexpr auto six_b = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 2);
constexpr auto four_a = io::ipv6_address::mapped(io::ipv4_address::from_octets(192, 0, 2, 1));
constexpr auto four_b = io::ipv6_address::mapped(io::ipv4_address::from_octets(192, 0, 2, 2));

constexpr std::int64_t july = timebase::days_from_civil(2026, 7, 1) * 86400;

// A question that left.
struct sent {
  time::instant at;
  io::ipv6_endpoint to;
  packet says;
};

// A server's clock says `date` when the loop's says 0.
struct server_clock {
  std::int64_t date = july; // seconds since 1970
  [[nodiscard]] timestamp at(time::instant now) const {
    return {static_cast<std::uint32_t>(date + now.ns / 1'000'000'000 + ntp::unix_epoch),
            static_cast<std::uint32_t>((static_cast<std::uint64_t>(now.ns % 1'000'000'000) << 32) /
                                       1'000'000'000)};
  }
};

// A plan and the time, which the test moves.
struct talk {
  explicit talk(const ask_options& how = {}, std::vector<io::ipv6_address> places = {six_a})
      : plan(how, {1, 2}, {}) {
    for (const auto& each : places)
      plan.found(each);
    plan.looked_up();
    plan.looked_up();
  }
  // Goes on until something is asked, or `most` is over, or the plan is.
  std::optional<sent> next_question(time::duration most = 1_h) {
    const time::instant stop = now + most;
    for (int turns = 0; turns < 100; ++turns) {
      const order does = plan.next(now);
      if (does.what == order::over)
        return std::nullopt;
      if (does.what == order::send)
        return asked.emplace_back(now, does.to, *ntp::decode(does.question));
      CHECK(does.until > now); // no turn without a wait
      if (does.until > stop) {
        now = stop;
        return std::nullopt;
      }
      now = does.until;
    }
    CHECK(false);
    return std::nullopt;
  }
  // The rest of the call, in silence.
  void wait_for_the_end() {
    while (next_question()) {
    }
  }
  [[nodiscard]] bool over() { return plan.next(now).what == order::over; }

  // What an honest server says that got the question 10 ms after it left, at once.
  [[nodiscard]] packet honest(const sent& question, time::duration way = 10_ms) const {
    packet p;
    p.mode = 4;
    p.stratum = 2;
    p.precision = -20;
    p.root_delay = 1u << 6;      // 2^-10 s, 976.5625 us
    p.root_dispersion = 1u << 5; // 488.28125 us
    p.origin = question.says.transmit;
    p.receive = p.transmit = clock.at(question.at + way);
    p.reference = clock.at(question.at);
    p.reference.seconds -= 60;
    return p;
  }
  void hear(const packet& says, const io::ipv6_endpoint& from) {
    std::array<std::byte, ntp::packet_size> bytes;
    (void)ntp::encode(says, bytes);
    plan.heard(bytes, from, now);
  }
  // Asks, and `edit`s the answer that comes 20 ms later.
  void exchange(const std::function<void(packet&)>& edit = {}) {
    const auto question = next_question();
    REQUIRE(question.has_value());
    now = now + 20_ms;
    packet says = honest(*question);
    if (edit)
      edit(says);
    hear(says, question->to);
  }

  asking plan;
  time::instant now{};
  server_clock clock;
  std::vector<sent> asked;
};

// How far `told.told` is from what the server's clock says at `told.when`.
double wrong_by(const answer& told, std::int64_t date) {
  const auto utc = told.at(told.when).utc();
  return static_cast<double>(utc.posix - date - told.when.ns / 1'000'000'000) +
         static_cast<double>(utc.fraction) * 0x1p-64 -
         static_cast<double>(told.when.ns % 1'000'000'000) / 1e9;
}
double size(double x) { return x < 0 ? -x : x; }

// How a plan for one server ends that gets `edit`ed answers to every question.
ask_error end_with(const std::function<void(packet&)>& edit) {
  talk t;
  while (const auto question = t.next_question()) {
    t.now = t.now + 20_ms;
    packet says = t.honest(*question);
    edit(says);
    t.hear(says, question->to);
  }
  REQUIRE(!t.plan.result().has_value());
  return t.plan.why();
}

} // namespace

// --- what is asked ----------------------------------------------------------------------------

TEST_CASE("ntp-keeper asking: a question says nothing but a new random number") {
  talk t;
  const order does = t.plan.next(t.now);
  REQUIRE(does.what == order::send);
  CHECK(does.to == (io::ipv6_endpoint{six_a, 123}));
  CHECK_EQ(std::to_integer<int>(does.question[0]), 0x23); // version 4, a client
  for (std::size_t i = 1; i < 40; ++i)
    CHECK_EQ(std::to_integer<int>(does.question[i]), 0);
  const timestamp first = ntp::decode(does.question)->transmit;
  CHECK(!first.zero());
  const auto second = t.next_question();
  REQUIRE(second.has_value());
  CHECK(second->says.transmit != first);
  asking other({}, {3, 4}, {});
  other.found(six_a);
  CHECK(ntp::decode(other.next({}).question)->transmit != first);
}

TEST_CASE("ntp-keeper asking: a silent server is asked three times in ten seconds") {
  talk t;
  t.wait_for_the_end();
  REQUIRE(t.asked.size() == 3);
  CHECK_EQ(t.asked[0].at.ns, 0);
  CHECK_EQ(t.asked[1].at.ns, (2_s).ns);
  CHECK_EQ(t.asked[2].at.ns, (6_s).ns);
  CHECK_EQ(t.now.ns, (10_s).ns);
  CHECK(!t.plan.result().has_value());
  CHECK(t.plan.why() == ask_error::nobody_answers);
}

TEST_CASE("ntp-keeper asking: the addresses take turns, a second apart, the families in turn") {
  talk t({.port = 1123}, {six_a, six_b, four_a});
  for (int i = 0; i < 4; ++i)
    REQUIRE(t.next_question().has_value());
  CHECK(t.asked[0].to == (io::ipv6_endpoint{six_a, 1123}));
  CHECK_EQ(t.asked[0].at.ns, 0);
  CHECK(t.asked[1].to == (io::ipv6_endpoint{four_a, 1123}));
  CHECK_EQ(t.asked[1].at.ns, (1_s).ns);
  CHECK(t.asked[2].to == (io::ipv6_endpoint{six_b, 1123}));
  CHECK_EQ(t.asked[2].at.ns, (2_s).ns);
  CHECK(t.asked[3].to == (io::ipv6_endpoint{six_a, 1123})); // again
  CHECK_EQ(t.asked[3].at.ns, (2_s).ns);
}

TEST_CASE("ntp-keeper asking: an address that is found late is asked late") {
  asking plan({}, {1, 2}, {});
  const order first = plan.next({});
  CHECK(first.what == order::wait);
  CHECK_EQ(first.until.ns, (10_s).ns);
  plan.looked_up();
  plan.found(four_a);
  plan.looked_up();
  const order second = plan.next(time::instant{} + 3_s);
  CHECK(second.what == order::send);
  CHECK(second.to.address() == four_a);
}

TEST_CASE("ntp-keeper asking: a question that cannot leave costs its address its turn") {
  talk t({}, {six_a, four_a});
  REQUIRE(t.next_question().has_value());
  t.plan.not_sent(t.now);
  const auto second = t.next_question();
  REQUIRE(second.has_value());
  CHECK(second->to.address() == four_a);
  CHECK_EQ(second->at.ns, 0); // at once
  const auto third = t.next_question();
  REQUIRE(third.has_value());
  CHECK(third->to.address() == six_a);
  CHECK_EQ(third->at.ns, (1_s).ns);
}

TEST_CASE("ntp-keeper asking: when no question can leave, there is no way") {
  talk t;
  while (t.next_question())
    t.plan.not_sent(t.now);
  CHECK_EQ(t.asked.size(), 10u); // each second
  CHECK(t.plan.why() == ask_error::no_way);

  talk one_left;
  REQUIRE(one_left.next_question().has_value());
  while (one_left.next_question())
    one_left.plan.not_sent(one_left.now);
  CHECK(one_left.plan.why() == ask_error::nobody_answers);
}

TEST_CASE("ntp-keeper asking: an address that no question will ever reach is given up at once") {
  talk t({}, {six_a, four_a, six_b});
  while (const auto question = t.next_question()) {
    const bool four = question->to.address() == four_a;
    t.plan.not_sent(t.now, four ? ask_error::no_way : ask_error::only_ipv6);
  }
  // The third address is not asked before the one of the other family.
  CHECK_EQ(t.asked.size(), 12u);
  CHECK_EQ(t.now.ns, (10_s).ns);
  CHECK(t.plan.why() == ask_error::no_way); // which may come yet, over IPv4

  talk nothing_else({}, {six_a, six_b});
  while (nothing_else.next_question())
    nothing_else.plan.not_sent(nothing_else.now, ask_error::only_ipv6);
  CHECK_EQ(nothing_else.asked.size(), 2u);
  CHECK_EQ(nothing_else.now.ns, 0);
  CHECK(nothing_else.plan.why() == ask_error::only_ipv6);

  talk four_too({}, {four_a});
  while (four_too.next_question())
    four_too.plan.not_sent(four_too.now, ask_error::only_ipv6);
  CHECK(four_too.plan.why() == ask_error::no_way);
}

TEST_CASE(
    "ntp-keeper asking: a question that the system refuses is tried once more, not for long") {
  talk t;
  while (t.next_question())
    t.plan.not_sent(t.now, ask_error::held_back, true);
  CHECK_EQ(t.asked.size(), 2u);
  CHECK_EQ(t.now.ns, (1_s).ns);
  CHECK(t.plan.why() == ask_error::held_back);

  // Refused now and then, with another reason between: that is none that lasts.
  talk mixed;
  for (bool refused = true; mixed.next_question(); refused = !refused)
    mixed.plan.not_sent(mixed.now, refused ? ask_error::held_back : ask_error::no_way, refused);
  CHECK_EQ(mixed.asked.size(), 10u);

  // A server that has answered is not given up: what it still has to say is heard, and ends the
  // call when nothing else is to come.
  talk half({.exchanges = 4});
  half.exchange();
  const auto slow = half.next_question();
  REQUIRE(slow.has_value());
  for (int i = 0; i < 2; ++i) {
    REQUIRE(half.next_question().has_value());
    half.plan.not_sent(half.now, ask_error::held_back, true);
  }
  CHECK(!half.over());
  half.hear(half.honest(*slow), slow->to);
  CHECK(half.over());
  CHECK(half.plan.result().has_value());
}

TEST_CASE("ntp-keeper asking: of several reasons the one that somebody can change is told") {
  using enum ask_error;
  const auto why = [](ask_error six, ask_error four) {
    talk t({}, {six_a, four_a});
    while (const auto question = t.next_question()) {
      const ask_error reason = question->to.address() == four_a ? four : six;
      t.plan.not_sent(t.now, reason, reason == held_back);
    }
    return t.plan.why();
  };
  CHECK(why(no_way, held_back) == held_back); // as with a firewall and without IPv6 outside
  CHECK(why(held_back, no_way) == held_back);
  CHECK(why(only_ipv6, held_back) == held_back);
  CHECK(why(no_way, no_memory) == no_memory);
  CHECK(why(no_memory, held_back) == held_back);
  CHECK(why(only_ipv6, no_way) == no_way);
}

TEST_CASE("ntp-keeper asking: that a name has no IPv4 address is said when the servers said so") {
  asking plan({}, {1, 2}, {});
  plan.found(six_a);
  plan.looked_up();
  CHECK(plan.next({}).what == order::send);
  plan.not_sent({}, ask_error::only_ipv6);
  CHECK(plan.next({}).what == order::wait); // for the other lookup
  plan.looked_up(ask_error::names_silent);
  CHECK(plan.next({}).what == order::over);
  CHECK(plan.why() == ask_error::names_silent);
}

// --- the name ---------------------------------------------------------------------------------

TEST_CASE("ntp-keeper asking: without an address the call ends at once, with the reason") {
  const auto ends = [](std::optional<ask_error> six, std::optional<ask_error> four) {
    asking plan({}, {1, 2}, {});
    plan.looked_up(six);
    CHECK(plan.next({}).what == order::wait);
    plan.looked_up(four);
    CHECK(plan.next({}).what == order::over);
    return plan.why();
  };
  using enum ask_error;
  CHECK(ends(no_such_name, no_such_name) == no_such_name);
  CHECK(ends(names_silent, no_such_name) == names_silent);
  CHECK(ends(no_such_name, names_failed) == names_failed);
  CHECK(ends(local_name, local_name) == local_name);
  CHECK(ends(std::nullopt, std::nullopt) == no_such_name); // an address that nobody can have

  asking slow({}, {1, 2}, {});
  slow.looked_up(no_such_name);
  CHECK(slow.next(time::instant{} + 10_s).what == order::over);
  CHECK(slow.why() == names_silent);
}

TEST_CASE("ntp-keeper asking: an address that no server can have is not asked") {
  const auto mapped = [](std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d) {
    return io::ipv6_address::mapped(io::ipv4_address::from_octets(a, b, c, d));
  };
  talk t({}, {io::ipv6_address::any(), io::ipv6_address::all_nodes(), mapped(0, 0, 0, 0),
              mapped(224, 0, 1, 1), mapped(255, 255, 255, 255)});
  CHECK(!t.next_question().has_value());
  CHECK(t.plan.why() == ask_error::no_such_name);
}

TEST_CASE("ntp-keeper asking: eight addresses are asked once each, and no ninth") {
  std::vector<io::ipv6_address> many;
  for (std::uint16_t i = 1; i <= 9; ++i) {
    many.push_back(io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, i));
    many.push_back(many.back()); // a second time
  }
  talk t({}, many);
  std::vector<io::ipv6_address> heard;
  while (const auto question = t.next_question())
    if (std::ranges::find(heard, question->to.address()) == heard.end())
      heard.push_back(question->to.address());
  CHECK_EQ(heard.size(), 8u);
  CHECK(std::ranges::find(heard, many.back()) == heard.end());
}

// --- what is believed -------------------------------------------------------------------------

TEST_CASE("ntp-keeper asking: one answer is enough") {
  talk t;
  t.exchange([](packet& p) { p.leap = 1; });
  CHECK(t.over());
  REQUIRE(t.plan.result().has_value());
  const answer& told = *t.plan.result();
  CHECK(size(wrong_by(told, july)) < 1e-8);
  // Half the round trip, half the root delay, the root dispersion, and 2^-20 s.
  CHECK_EQ(told.error.ns, 10'000'000 + 488'281 + 488'281 + 953 + 2);
  CHECK_EQ(told.round_trip.ns, 20'000'000);
  CHECK_EQ(int{told.stratum}, 2);
  CHECK(told.leap == leap_second::inserted);
  CHECK(told.server == six_a);
  CHECK_EQ(told.when.ns, (20_ms).ns);
}

TEST_CASE("ntp-keeper asking: a server that takes its time is not blamed for it") {
  talk t;
  const auto question = t.next_question();
  t.now = t.now + 520_ms;
  packet says = t.honest(*question);
  says.transmit = t.clock.at(question->at + 510_ms);
  t.hear(says, question->to);
  REQUIRE(t.plan.result().has_value());
  CHECK(size(wrong_by(*t.plan.result(), july)) < 1e-8);
  CHECK(t.plan.result()->round_trip < 21_ms);
}

TEST_CASE("ntp-keeper asking: a way that is slower one way only is within the error") {
  talk t;
  const auto question = t.next_question();
  t.now = t.now + 400_ms;
  t.hear(t.honest(*question, 390_ms), question->to); // 390 ms there, 10 ms back
  REQUIRE(t.plan.result().has_value());
  const answer& told = *t.plan.result();
  CHECK(size(wrong_by(told, july) - 0.190) < 1e-6);
  CHECK(told.error > 200_ms && told.error < 202_ms);
}

TEST_CASE("ntp-keeper asking: the year is right from 1972 to 2108, whatever this clock says") {
  for (const std::int64_t year : {1973, 1999, 2026, 2036, 2037, 2100, 2107}) {
    talk t;
    t.clock.date = timebase::days_from_civil(year, 3, 1) * 86400;
    t.exchange();
    REQUIRE(t.plan.result().has_value());
    CHECK(size(wrong_by(*t.plan.result(), t.clock.date)) < 1e-8);
  }
  // The second in which the 32 bits begin again, 7 February 2036, 06:28:16.
  talk t;
  t.clock.date = (std::int64_t{1} << 32) - ntp::unix_epoch;
  t.next_question();
  t.now = t.now + 20_ms;
  packet says = t.honest(t.asked[0]);
  says.receive = timestamp::from_raw(0xffff'ffff'fd70'a3d7); // 10 ms before
  says.transmit = timestamp::from_raw(0x0000'0000'028f'5c29);
  says.reference = {0xffff'ff00, 0};
  t.hear(says, t.asked[0].to);
  REQUIRE(t.plan.result().has_value());
  CHECK_EQ(t.plan.result()->at(t.now).utc().posix, t.clock.date);
}

TEST_CASE("ntp-keeper asking: a server that refuses is not asked again, and says why") {
  const auto kiss = [](std::uint32_t code) {
    return [code](packet& p) { p.stratum = 0, p.reference_id = code; };
  };
  using enum ask_error;
  const std::pair<std::function<void(packet&)>, ask_error> table[] = {
      {kiss(ntp::rate_code), asked_too_often},
      {kiss(ntp::deny_code), refuses},
      {kiss(ntp::rstr_code), refuses},
      {kiss(ntp::code("INIT")), not_synchronized},
      {kiss(ntp::code("STEP")), not_synchronized},
      {kiss(ntp::code("XYZZ")), refuses},
      {kiss(0), refuses},
      {[](packet& p) { p.leap = 3; }, not_synchronized},
      {[](packet& p) { p.stratum = 16; }, not_synchronized},
      {[](packet& p) { p.stratum = 255; }, not_synchronized},
      {[](packet& p) { p.root_delay = 2u << 16; }, too_uncertain},
      {[](packet& p) { p.root_delay = 0xffff'ffff; }, too_uncertain},
      {[](packet& p) { p.root_dispersion = 1u << 16; }, too_uncertain},
      {[](packet& p) { p.root_dispersion = 0xffff'ffff; }, too_uncertain},
      {[](packet& p) { p.precision = 0; }, too_uncertain},
      {[](packet& p) { p.precision = 127; }, too_uncertain},
      {[](packet& p) { p.transmit.seconds += 2; }, clock_jumped},
  };
  for (const auto& [edit, why] : table) {
    talk t({}, {six_a, four_a});
    t.exchange(edit);
    const time::instant heard = t.now;
    const auto next = t.next_question();
    REQUIRE(next.has_value());
    CHECK(next->to.address() == four_a);
    // The other address at once, or later when it may be the same server, which wants fewer.
    CHECK(next->at == (why == asked_too_often ? heard + 2_s : heard));
    t.now = t.now + 20_ms;
    packet says = t.honest(*next);
    edit(says);
    t.hear(says, next->to);
    CHECK(t.over()); // nobody is left
    CHECK(!t.plan.result().has_value());
    CHECK(t.plan.why() == why);
  }
}

TEST_CASE("ntp-keeper asking: the last values that are believed") {
  const std::function<void(packet&)> table[] = {
      [](packet& p) { p.stratum = 1; },
      [](packet& p) { p.stratum = 15; },
      [](packet& p) { p.version = 3; },
      [](packet& p) { p.root_delay = (2u << 16) - 200, p.root_dispersion = 0; },
      [](packet& p) { p.root_delay = 0, p.root_dispersion = (1u << 16) - 100; },
      [](packet& p) { p.precision = -128; },
      [](packet& p) { p.precision = -1; },
      [](packet& p) { p.reference = {}; }, // it does not say
      [](packet& p) { p.reference = p.transmit; },
      [](packet& p) { p.poll = 127; },
  };
  for (const auto& edit : table) {
    talk t;
    t.exchange(edit);
    REQUIRE(t.plan.result().has_value());
    CHECK(size(wrong_by(*t.plan.result(), july)) < 1e-8);
    CHECK(t.plan.result()->error < 1100_ms);
  }
}

TEST_CASE("ntp-keeper asking: an answer without sense is not believed, and asked for again") {
  const std::function<void(packet&)> table[] = {
      [](packet& p) { p.mode = 3; },
      [](packet& p) { p.mode = 5; },
      [](packet& p) { p.version = 2; },
      [](packet& p) { p.version = 5; },
      [](packet& p) { p.receive = {}; },
      [](packet& p) { p.transmit = {}, p.reference = {}; },
      [](packet& p) { p.transmit.seconds -= 1; },
      [](packet& p) { p.reference = p.transmit, p.reference.fraction += 1; },
      // The last second of a day at whose end one more comes: it is one of two.
      [](packet& p) {
        p.leap = 1;
        p.receive.seconds = p.transmit.seconds = p.reference.seconds = 86'399;
      },
  };
  for (const auto& edit : table) {
    CHECK(end_with(edit) == ask_error::broken_answer);
    talk t;
    t.exchange(edit);
    CHECK(!t.over());
    t.exchange();
    CHECK(t.plan.result().has_value());
    CHECK_EQ(t.asked.size(), 2u);
  }
}

TEST_CASE("ntp-keeper asking: a datagram that answers no question changes nothing") {
  talk t;
  const auto question = t.next_question();
  REQUIRE(question.has_value());
  t.now = t.now + 20_ms;
  const packet good = t.honest(*question);
  packet guess = good;
  guess.origin.fraction ^= 2;
  t.hear(guess, question->to);
  guess.origin = {};
  t.hear(guess, question->to);
  t.hear(good, {six_b, 123});
  t.hear(good, {six_a, 124});
  std::array<std::byte, ntp::packet_size> bytes;
  (void)ntp::encode(good, bytes);
  t.plan.heard(std::span(bytes).first(47), question->to, t.now);
  t.plan.heard({}, question->to, t.now);
  CHECK(!t.over());
  t.wait_for_the_end();
  CHECK(t.plan.why() == ask_error::nobody_answers);
  t.hear(good, question->to); // too late
  CHECK(!t.plan.result().has_value());
}

TEST_CASE("ntp-keeper asking: an answer counts once") {
  talk t({.exchanges = 2});
  const auto question = t.next_question();
  t.now = t.now + 20_ms;
  const packet first = t.honest(*question);
  t.hear(first, question->to);
  const time::instant heard = t.now;
  t.now = t.now + 1_s;
  t.hear(first, question->to); // again, which would be a round trip of a second
  t.exchange([](packet& p) { p.stratum = 0; });
  REQUIRE(t.plan.result().has_value());
  CHECK(t.plan.result()->when == heard);
}

TEST_CASE("ntp-keeper asking: the answer to an earlier question is as good, and ends the call") {
  talk t;
  const auto first = t.next_question();
  REQUIRE(t.next_question().has_value());
  t.now = t.now + 500_ms;
  t.hear(t.honest(*first, 1250_ms), first->to);
  CHECK(t.over());
  REQUIRE(t.plan.result().has_value());
  CHECK(t.plan.result()->round_trip >= 2500_ms);
  CHECK(size(wrong_by(*t.plan.result(), july)) < 1e-8);
}

// --- several questions ------------------------------------------------------------------------

TEST_CASE("ntp-keeper asking: of several exchanges the shortest round trip counts") {
  talk t({.exchanges = 3});
  const time::duration ways[] = {40_ms, 10_ms, 30_ms};
  for (const time::duration way : ways) {
    const auto question = t.next_question();
    REQUIRE(question.has_value());
    t.now = t.now + way * 2;
    t.hear(t.honest(*question, way), question->to);
  }
  CHECK(t.over());
  REQUIRE(t.asked.size() == 3);
  CHECK_EQ(t.asked[1].at.ns, (2_s).ns);
  CHECK_EQ(t.asked[2].at.ns, (4_s).ns);
  REQUIRE(t.plan.result().has_value());
  CHECK_EQ(t.plan.result()->when.ns, (2020_ms).ns);
  CHECK(t.plan.result()->error < 12_ms);
}

TEST_CASE("ntp-keeper asking: a lost exchange is not made up for, and the time limit holds") {
  talk lost({.exchanges = 2});
  lost.exchange();
  lost.wait_for_the_end();
  CHECK_EQ(lost.asked.size(), 2u);
  CHECK_EQ(lost.now.ns, (4_s).ns); // two seconds after the last question
  CHECK(lost.plan.result().has_value());

  talk cut({.within = 3_s, .exchanges = 8});
  cut.exchange();
  cut.wait_for_the_end();
  CHECK_EQ(cut.asked.size(), 2u);
  CHECK_EQ(cut.now.ns, (3_s).ns);
  CHECK(cut.plan.result().has_value());
}

TEST_CASE("ntp-keeper asking: the last answer is waited for when an earlier one comes late") {
  talk t({.exchanges = 2});
  const auto lost = t.next_question();
  t.exchange(); // the second question to a server that was slow with the first
  const auto last = t.next_question();
  REQUIRE(last.has_value());
  t.now = t.now + 1_ms;
  t.hear(t.honest(*lost), lost->to);
  CHECK(!t.over());
  t.now = t.now + 9_ms;
  t.hear(t.honest(*last, 5_ms), last->to);
  CHECK(t.over());
  REQUIRE(t.plan.result().has_value());
  CHECK_EQ(t.plan.result()->round_trip.ns, 10'000'000);
}

TEST_CASE("ntp-keeper asking: a refusal after an answer ends the call with the answer") {
  talk t({.exchanges = 4}, {six_a, four_a});
  t.exchange();
  t.exchange([](packet& p) { p.stratum = 0, p.reference_id = ntp::rate_code; });
  CHECK(t.over());
  CHECK(t.plan.result().has_value());
  CHECK_EQ(t.asked.size(), 2u);
}

TEST_CASE("ntp-keeper asking: a clock that is set while it is asked is not believed") {
  talk t({.exchanges = 2}, {six_a, four_b});
  t.exchange();
  t.clock.date += 1;
  t.exchange();
  CHECK(!t.over());
  t.exchange(); // the other address, from the start
  CHECK(t.asked.back().to.address() == four_b);
  t.exchange();
  CHECK(t.over());
  REQUIRE(t.plan.result().has_value());
  CHECK(t.plan.result()->server == four_b);
  CHECK_EQ(t.asked.size(), 4u);

  // What the first server's clock did is not in the second one's error.
  talk uneasy({.exchanges = 3}, {six_a, four_b});
  uneasy.exchange();
  const auto later = [](packet& p) {
    p.receive.fraction += 1u << 28, p.transmit.fraction += 1u << 28; // 62.5 ms
  };
  uneasy.exchange(later);
  uneasy.clock.date += 1;
  for (int i = 0; i < 4; ++i)
    uneasy.exchange();
  CHECK(uneasy.over());
  REQUIRE(uneasy.plan.result().has_value());
  CHECK(uneasy.plan.result()->error < 12_ms);

  talk alone({.exchanges = 2});
  alone.exchange();
  alone.clock.date -= 1;
  alone.exchange();
  CHECK(alone.over());
  CHECK(alone.plan.why() == ask_error::clock_jumped);
}

TEST_CASE("ntp-keeper asking: a clock that is being adjusted makes the error larger") {
  const auto error_after = [](std::uint32_t fraction) {
    talk t({.exchanges = 2});
    t.exchange();
    t.exchange([&](packet& p) { p.receive.fraction += fraction, p.transmit.fraction += fraction; });
    REQUIRE(t.plan.result().has_value());
    return t.plan.result()->error;
  };
  const time::duration steady = error_after(0);
  CHECK(steady < 12_ms);
  CHECK(error_after(1u << 26) == steady); // 15.6 ms, which the round trips explain
  const time::duration more = error_after(1u << 28) - steady; // 62.5 ms, less 20 ms of them
  CHECK(more > 42_ms && more < 43_ms);
}

TEST_CASE("ntp-keeper asking: a clock that was set forward between two stamps is in the error") {
  // The way there and back is 20 ms. The clock is right after the step, or it was before.
  for (const double step : {0.021, 0.03, 0.1, 0.5, 0.9}) {
    for (const time::duration there : {1_ms, 10_ms, 19_ms}) {
      talk t;
      const auto question = t.next_question();
      t.now = t.now + 20_ms;
      packet says = t.honest(*question, there);
      says.transmit.fraction += static_cast<std::uint32_t>(step * 0x1p32);
      t.hear(says, question->to);
      REQUIRE(t.plan.result().has_value());
      const answer& told = *t.plan.result();
      const double error = static_cast<double>(told.error.ns) / 1e9;
      CHECK(size(wrong_by(told, july)) < error);
      CHECK(size(wrong_by(told, july) - step) < error);
      CHECK(error < step / 2 + 0.012); // and is no larger than that takes
      CHECK_EQ(told.round_trip.ns, 20'000'000);
    }
  }
}

TEST_CASE("ntp-keeper asking: once one address has answered, the others count no more") {
  talk t({.exchanges = 2}, {six_a, four_b});
  const auto slow = t.next_question();
  const auto other = t.next_question();
  REQUIRE(other.has_value());
  t.now = t.now + 20_ms;
  t.hear(t.honest(*other), other->to);
  packet differs = t.honest(*slow);
  differs.receive.seconds += 5, differs.transmit.seconds += 5; // two clocks, neither of them set
  t.hear(differs, slow->to);
  packet refuses = differs;
  refuses.stratum = 0;
  refuses.reference_id = ntp::rate_code;
  t.hear(refuses, slow->to);
  CHECK(!t.over());
  t.exchange();
  CHECK(t.over());
  REQUIRE(t.plan.result().has_value());
  CHECK(t.plan.result()->server == four_b);
  CHECK(t.plan.result()->error < 12_ms);
  CHECK_EQ(t.asked.size(), 3u);

  talk refused({.exchanges = 2}, {six_a, four_b});
  const auto first = refused.next_question();
  const auto second = refused.next_question();
  refused.now = refused.now + 20_ms;
  refused.hear(refused.honest(*second), second->to);
  packet no = refused.honest(*first);
  no.stratum = 0;
  refused.hear(no, first->to);
  CHECK(!refused.over()); // the second exchange is still to come
}

TEST_CASE("ntp-keeper asking: a server gets eight questions at most, unanswered ones included") {
  talk t({.within = 60_s, .exchanges = 8});
  REQUIRE(t.next_question().has_value()); // 0, 2 and 6 s: no answer to the first two
  REQUIRE(t.next_question().has_value());
  for (int i = 0; i < 6; ++i)
    t.exchange();
  CHECK(t.over());
  CHECK_EQ(t.asked.size(), 8u);

  talk whole({.within = 15_s, .exchanges = 8});
  for (int i = 0; i < 8; ++i)
    whole.exchange();
  CHECK(whole.over());
  CHECK_EQ(whole.asked.back().at.ns, (14_s).ns);
}

// --- the answer as a clock --------------------------------------------------------------------

TEST_CASE("ntp-keeper asking: the answer goes on as a clock, less and less sure") {
  talk t;
  t.exchange();
  const answer told = *t.plan.result();
  const ntp::reading soon = told.at(told.when);
  CHECK(soon.error() - told.error < 1_us);
  const ntp::reading later = told.at(told.when + 24_h);
  CHECK_EQ(later.utc().posix, soon.utc().posix + 86400);
  CHECK_EQ(later.utc().fraction, soon.utc().fraction);
  const time::duration more = later.error() - told.error;
  CHECK(more >= 1296_ms && more < 1297_ms); // 15 parts in a million of a day
  const ntp::reading before = told.at(told.when - 1_h);
  CHECK_EQ(before.utc().posix, soon.utc().posix - 3600);
  CHECK(before.error() - told.error >= 54_ms);
  answer at_begin = told;
  at_begin.when = {};
  constexpr time::instant ages_ago{std::numeric_limits<std::int64_t>::min()};
  const time::duration after_292_years = at_begin.at(ages_ago).error();
  CHECK(after_292_years > 38_h && after_292_years < 39_h);
}

TEST_CASE("ntp-keeper asking: a leap second that may come is in the error after midnight") {
  for (const int leap : {0, 1, 2}) {
    talk t;
    t.clock.date = july + 86400 - 100; // a hundred seconds before midnight
    t.exchange([&](packet& p) { p.leap = static_cast<std::uint8_t>(leap); });
    const answer told = *t.plan.result();
    CHECK(told.leap == static_cast<leap_second>(leap));
    CHECK(told.at(told.when + 99_s).error() < 20_ms);
    const time::duration after = told.at(told.when + 100_s).error();
    CHECK(leap == 0 ? after < 20_ms : after > 1_s && after < 1020_ms);
  }
}

// --- the errors -------------------------------------------------------------------------------

TEST_CASE("ntp-keeper asking: every reason has a text and a code") {
  std::vector<std::string_view> texts;
  for (const auto& each : ntp::errors_of(ask_error{}).entries) {
    const std::string_view text = each.text;
    CHECK(!text.empty());
    CHECK(std::ranges::find(texts, text) == texts.end());
    texts.push_back(text);
  }
  CHECK_EQ(texts.size(), 21u);
  using enum ask_error;
  const std::pair<ask_error, errc> codes[] = {
      {no_such_name, errc::not_found},           {local_name, errc::not_found},
      {names_silent, errc::timed_out},           {names_failed, errc::host_unreachable},
      {nobody_answers, errc::timed_out},         {no_way, errc::host_unreachable},
      {only_ipv6, errc::network_unreachable},    {no_cable, errc::network_unreachable},
      {no_address, errc::network_unreachable},   {no_name_server, errc::network_unreachable},
      {not_running, errc::network_unreachable},  {asked_too_often, errc::connection_refused},
      {refuses, errc::connection_refused},       {not_synchronized, errc::io_failure},
      {too_uncertain, errc::io_failure},         {clock_jumped, errc::io_failure},
      {broken_answer, errc::protocol_violation}, {bad_options, errc::invalid_argument},
      {no_random_numbers, errc::io_failure},     {no_memory, errc::no_space},
      {held_back, errc::host_unreachable}};
  for (const auto& [why, code] : codes)
    CHECK(ntp::to_errc(why) == code);
}

TEST_CASE("ntp-keeper asking: the options that cannot be") {
  CHECK(ask_options{}.valid());
  CHECK((ask_options{.within = 1_ns, .exchanges = 8, .port = 65535}.valid()));
  CHECK(!ask_options{.within = time::duration::zero()}.valid());
  CHECK(!ask_options{.exchanges = 0}.valid());
  CHECK(!ask_options{.exchanges = 9}.valid());
  CHECK(!ask_options{.port = 0}.valid());
}
