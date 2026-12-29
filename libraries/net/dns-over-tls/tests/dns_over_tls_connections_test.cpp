// Connections to name servers that are kept (vtr/dns/kept_connections.hpp), under a resolver,
// against servers that answer late, in another order, not at all, or hang up: what a lookup finds,
// how long it takes, and how many connections there are.
#include "name_servers.hpp"

using namespace name_servers;
using reply = dns::testing::server_script::reply;

namespace {

// Within a tenth of a second: a connection takes some milliseconds.
bool about(duration took, duration expected) {
  return took >= expected && took <= expected + milliseconds(100);
}

} // namespace

TEST_CASE("dns kept: a hundred names at once go over one connection, answered in any order") {
  lab here;
  here.first.react = [&](const question& of) {
    return says{.after = milliseconds((of.name.back() * 37) % 100)};
  };
  here.run([](lab& in) -> task<void> {
    for (unsigned i = 0; i < 100; ++i)
      in.start("name" + std::to_string(i) + ".example");
    co_await in.sleep(milliseconds(200));
  }(here));
  CHECK_EQ(std::ranges::count_if(here.ends, &ending::found), 100);
  CHECK_EQ(here.first.connections, 1u);
  CHECK_EQ(here.first.asked.size(), 100u);
}

TEST_CASE("dns kept: a connection goes on for the lookups after its first one, and ends 10 s after "
          "the last answer") {
  lab here;
  here.run([](lab& in) -> task<void> {
    for (unsigned i = 0; i < 5; ++i) {
      CHECK((co_await in.ask("name" + std::to_string(i) + ".example")).found());
      co_await in.sleep(seconds(9));
    }
    CHECK_EQ(in.first.open, 1u);
    co_await in.sleep(milliseconds(1100));
    CHECK_EQ(in.first.open, 0u);
    CHECK_EQ(in.tried, 1u);
    CHECK((co_await in.ask("later.example")).found());
    CHECK_EQ(in.tried, 2u);
  }(here));
}

TEST_CASE("dns kept: a server that hangs up after each answer still answers all") {
  lab here;
  here.first.hangs_up_after = 1;
  here.first.react = [](const question&) { return says{.after = milliseconds(5)}; };
  here.run([](lab& in) -> task<void> {
    for (unsigned i = 0; i < 20; ++i)
      in.start("name" + std::to_string(i) + ".example");
    co_await in.sleep(seconds(2));
  }(here));
  CHECK_EQ(std::ranges::count_if(here.ends, &ending::found), 20);
  CHECK_EQ(here.first.connections, 20u);
}

TEST_CASE("dns kept: a server that hangs up without an answer is asked once more, and then left "
          "alone") {
  lab here;
  here.first.react = [](const question&) { return says{.hangs_up = true}; };
  here.run([](lab& in) -> task<void> {
    const ending got = co_await in.ask("www.example");
    CHECK(got.code == dns::status::server_failure);
    CHECK(about(got.took, {}));
    CHECK_EQ(in.tried, 2u);
    REQUIRE(in.lines.trouble() != nullptr);
    CHECK(in.lines.trouble()->code == errc::connection_reset);
    // Another name within that second is not asked at all.
    CHECK((co_await in.ask("other.example")).code == dns::status::server_failure);
    CHECK_EQ(in.tried, 2u);
    in.first.react = [](const question&) { return says{}; };
    co_await in.sleep(milliseconds(1100));
    CHECK((co_await in.ask("other.example")).found());
    CHECK(in.lines.trouble() == nullptr);
  }(here));
}

TEST_CASE(
    "dns kept: while the way to a server is cut, its dead connection leads to no more attempts "
    "than none would, and the names are back within 10 s of it") {
  lab here;
  here.run([](lab& in) -> task<void> {
    CHECK((co_await in.ask("before.example")).found());
    in.first.dead.insert(0);
    in.takes = refused;
    unsigned names = 0;
    const auto next = [&] { return "name" + std::to_string(names++) + ".example"; };
    for (unsigned half = 0; half < 20; ++half) {
      in.start(next());
      co_await in.sleep(milliseconds(500));
    }
    CHECK(in.tried >= 3);
    CHECK(in.tried <= 5); // the first, and at 2, 3, 5 and 9 s
    in.takes = {};
    const instant back = in.net.loop().now();
    while (!(co_await in.ask(next())).found())
      co_await in.sleep(milliseconds(100));
    CHECK(in.net.loop().now() - back <= seconds(10));
  }(here));
}

TEST_CASE("dns kept: a dead connection does not come back when the one after it has answered and "
          "ends") {
  lab here;
  here.run([](lab& in) -> task<void> {
    CHECK((co_await in.ask("before.example")).found());
    in.first.dead.insert(0);
    in.first.hangs_up_after = 1;
    in.start("one.example"); // on a second connection after 2 s, which then ends
    co_await in.sleep(seconds(3));
    CHECK(in.ends.back().found());
    const ending later = co_await in.ask("later.example");
    CHECK(later.found());
    CHECK(about(later.took, {}));
  }(here));
}

TEST_CASE("dns kept: a question is repeated on a second connection, too, when another was answered "
          "just after it left") {
  lab here;
  here.run([](lab& in) -> task<void> {
    CHECK((co_await in.ask("before.example")).found());
    in.first.react = [](const question& of) {
      return says{.after = of.name == "slow" && of.connection == 0 ? never : milliseconds(5)};
    };
    in.start("slow.example");
    in.start("other.example");
    co_await in.sleep(milliseconds(500));
    CHECK(in.ends.back().found());
    in.first.dead.insert(0);
    co_await in.sleep(seconds(12));
    const ending& slow = in.ends[in.ends.size() - 2];
    CHECK(slow.found());
    CHECK(about(slow.took, seconds(6))); // its second repetition
  }(here));
}

TEST_CASE("dns kept: a server is not blamed for a connection on which it was asked nothing") {
  lab here;
  here.takes = milliseconds(200);
  here.run([](lab& in) -> task<void> {
    for (unsigned i = 0; i < 3; ++i) { // each gives up during the handshake
      in.start("name" + std::to_string(i) + ".example", milliseconds(100));
      co_await in.sleep(seconds(11));
      CHECK(in.lines.trouble() == nullptr);
    }
    CHECK_EQ(in.first.connections, 3u);
    CHECK_EQ(in.first.asked.size(), 0u);
    CHECK((co_await in.ask("now.example")).found());
  }(here));
}

TEST_CASE("dns kept: a server that is not there is tried after 1 s, 2 s, and so on to 10 s") {
  lab here;
  here.names.set_servers(std::array{io::ipv6_endpoint(io::ipv6_address::loopback(), 1000)});
  here.run([](lab& in) -> task<void> {
    for (unsigned second = 0; second < 200; ++second) {
      const ending got = co_await in.ask("name" + std::to_string(second) + ".example");
      CHECK(got.code == dns::status::server_failure);
      co_await in.sleep(seconds(1) - got.took);
    }
    CHECK(in.lines.trouble() != nullptr && in.lines.trouble()->code == errc::connection_refused);
    // At 0, 1, 3, 7, 15 s, and from then on each 10 s, or by the next lookup, 11 s.
    CHECK(in.tried >= 21 && in.tried <= 24);
    const unsigned before = in.tried;
    in.lines.forget(); // a new network
    (void)co_await in.ask("now.example");
    CHECK_EQ(in.tried, before + 1);
  }(here));
}

TEST_CASE("dns kept: the second server answers when the first cannot be had, at once") {
  lab here;
  here.two_servers();
  here.first.react = [](const question&) { return says{.hangs_up = true}; };
  here.run([](lab& in) -> task<void> {
    const ending got = co_await in.ask("www.example");
    CHECK(got.found());
    CHECK(about(got.took, {}));
    CHECK(in.lines.trouble() == nullptr); // one answers
  }(here));
}

TEST_CASE(
    "dns kept: a dead connection costs one wait of 2 s, for the question is asked on a second "
    "one, and never on a third") {
  lab here;
  here.run([](lab& in) -> task<void> {
    CHECK((co_await in.ask("before.example")).found());
    in.first.dead.insert(0); // another network, or a sleep: nobody hears it any more
    const ending got = co_await in.ask("www.example");
    CHECK(got.found());
    CHECK(about(got.took, seconds(2)));
    CHECK_EQ(in.tried, 2u);
    // New questions go to the new one.
    CHECK(about((co_await in.ask("next.example")).took, {}));
    CHECK_EQ(in.first.asked.back().connection, 1u);
    CHECK_EQ(in.first.open, 2u);
    co_await in.sleep(seconds(9));
    CHECK_EQ(in.first.open, 1u); // the dead one is closed
    in.first.dead.insert({1, 2, 3, 4});
    in.start("silent.example");
    co_await in.sleep(milliseconds(500));
    CHECK(in.first.open <= 2);
    co_await in.sleep(seconds(5));
    CHECK_EQ(in.first.open, 2u);
  }(here));
}

TEST_CASE("dns kept: a server that is slow with one name is not taken for dead while it answers "
          "others") {
  lab here;
  here.first.react = [](const question& of) {
    return says{.after = of.name == "slow" ? seconds(5) : milliseconds(1)};
  };
  here.run([](lab& in) -> task<void> {
    const std::size_t slow = in.start("slow.example");
    for (unsigned i = 0; i < 12; ++i) {
      CHECK((co_await in.ask("name" + std::to_string(i) + ".example")).found());
      co_await in.sleep(milliseconds(500));
    }
    CHECK(in.ends[slow].found());
    CHECK(about(in.ends[slow].took, seconds(5)));
    CHECK_EQ(in.first.connections, 1u);
    CHECK_EQ(in.first.asked.size(), 13u); // repeating it would change nothing
  }(here));
}

TEST_CASE("dns kept: late answers to questions that were given up do not keep a connection") {
  lab here;
  here.first.react = [](const question&) { return says{.after = seconds(1)}; };
  here.run([](lab& in) -> task<void> {
    for (unsigned i = 0; i < 30; ++i) {
      CHECK((co_await in.ask("name" + std::to_string(i) + ".example", milliseconds(500))).code ==
            dns::status::timed_out);
    }
    CHECK(in.first.connections >= 2);
  }(here));
}

TEST_CASE("dns kept: a handshake outlives the lookups that are less patient than it") {
  lab here;
  here.takes = seconds(3);
  here.run([](lab& in) -> task<void> {
    for (unsigned i = 0; i < 3; ++i)
      CHECK((co_await in.ask("name.example", seconds(1))).code == dns::status::timed_out);
    CHECK((co_await in.ask("name.example", seconds(1))).found());
    CHECK_EQ(in.tried, 1u);
  }(here));
}

TEST_CASE("dns kept: a connection that is never made is given up after 10 s") {
  lab here;
  here.takes = never;
  here.run([](lab& in) -> task<void> {
    in.start("www.example");
    co_await in.sleep(milliseconds(9900));
    CHECK(in.lines.trouble() == nullptr);
    co_await in.sleep(milliseconds(200));
    REQUIRE(in.lines.trouble() != nullptr);
    CHECK(in.lines.trouble()->code == errc::timed_out);
  }(here));
}

TEST_CASE("dns kept: a server that answers what nobody asked is hung up on") {
  lab here;
  here.first.react = [](const question&) { return says{.id_off_by = 7}; };
  here.run([](lab& in) -> task<void> {
    CHECK((co_await in.ask("www.example")).code == dns::status::server_failure);
    REQUIRE(in.lines.trouble() != nullptr);
    CHECK(in.lines.trouble()->code == errc::protocol_violation);
    co_await in.sleep(milliseconds(100));
    CHECK_EQ(in.first.open, 0u);
  }(here));
}

TEST_CASE("dns kept: an answer that is cut short, or a server's failure, is a failure, and the "
          "connection stays") {
  for (const reply how : {reply::truncated, reply::server_failure, reply::refused}) {
    lab here;
    here.first.react = [&](const question& of) {
      return says{.how = of.name == "bad" ? how : reply::answer};
    };
    here.run([](lab& in) -> task<void> {
      CHECK((co_await in.ask("bad.example")).code == dns::status::server_failure);
      CHECK((co_await in.ask("good.example")).found());
      CHECK_EQ(in.tried, 1u);
      CHECK(in.lines.trouble() == nullptr); // it was private, and said no
    }(here));
  }
}

TEST_CASE("dns kept: forget() asks what is open on a new connection") {
  lab here;
  here.run([](lab& in) -> task<void> {
    CHECK((co_await in.ask("before.example")).found());
    in.first.dead.insert(0);
    const std::size_t open = in.start("open.example");
    co_await in.sleep(milliseconds(100));
    in.lines.forget();
    co_await in.sleep(milliseconds(100));
    CHECK(in.ends[open].found());
    CHECK_EQ(in.first.open, 1u);
  }(here));
}

TEST_CASE("dns kept: other servers take the place of those before, whose questions fail") {
  lab here;
  here.first.react = [](const question&) { return says{.after = never}; };
  here.run([](lab& in) -> task<void> {
    in.start("one.example");
    co_await in.sleep(milliseconds(10));
    for (std::uint16_t port = 1000; port < 1003; ++port) {
      in.names.set_servers(std::array{io::ipv6_endpoint(io::ipv6_address::loopback(), port)});
      (void)co_await in.ask("two.example", milliseconds(100));
    }
    in.names.set_servers(std::array{in.second.at()});
    CHECK((co_await in.ask("three.example")).found());
  }(here));
}

TEST_CASE("dns kept: connections end with the object, also in the middle of a handshake") {
  for (const duration takes : {duration{}, seconds(5)}) {
    lab here;
    here.takes = takes;
    here.run([](lab& in) -> task<void> {
      std::optional<lab::lines_type> lines(
          std::in_place, opener{&in.net, &in.numbers, &in.tried, &in.takes}, in.net.loop());
      {
        dns::name host;
        REQUIRE(host.assign("www.example"));
        lab::lines_type::question one(*lines, in.first.at(), host, dns::type_a);
        co_await in.sleep(milliseconds(100));
      }
      lines.reset();
      co_await in.sleep(milliseconds(100));
      CHECK_EQ(in.first.open, 0u);
    }(here));
  }
}

TEST_CASE("dns kept: a server that hangs up between two questions is noticed at once, and not "
          "blamed") {
  lab here;
  here.first.hangs_up_after = 1;
  here.run([](lab& in) -> task<void> {
    for (unsigned i = 1; i <= 5; ++i) {
      const ending got = co_await in.ask("name" + std::to_string(i) + ".example");
      CHECK(got.found());
      CHECK(about(got.took, {}));
      co_await in.sleep(milliseconds(100));
      CHECK_EQ(in.first.open, 0u);
      CHECK_EQ(in.tried, i);
    }
  }(here));
}

TEST_CASE("dns kept: answers in pieces are put together, and one that is too long fails alone") {
  lab here({.in_pieces = true});
  here.first.react = [](const question& of) {
    return says{.at_least = of.name == "long" ? 60'000u : 0u};
  };
  here.run([](lab& in) -> task<void> {
    const std::size_t before = in.start("before.example");
    const std::size_t too_long = in.start("long.example");
    const std::size_t after = in.start("after.example");
    co_await in.sleep(seconds(1));
    CHECK(in.ends[before].found());
    CHECK(in.ends[after].found());
    CHECK(in.ends[too_long].code == dns::status::server_failure);
    CHECK_EQ(in.tried, 1u);
  }(here));
}

TEST_CASE("dns kept: a server that reads nothing holds up its lookups for their time, and no "
          "connection for longer than 10 s") {
  lab here;
  here.first.reads_nothing = true;
  here.run([](lab& in) -> task<void> {
    // More than the 64 KiB that a stream takes without a reader.
    for (unsigned i = 0; i < 1000; ++i)
      in.start("name" + std::to_string(i) + ".example");
    co_await in.sleep(seconds(12));
    CHECK_EQ(std::ranges::count_if(in.ends, [](const ending& each) { return !each.code; }), 0);
    CHECK_EQ(std::ranges::count_if(in.ends, &ending::found), 0);
    in.first.reads_nothing = false;
    co_await in.sleep(seconds(45));
    CHECK((co_await in.ask("later.example")).found());
  }(here));
}

namespace {

// What the evenings below saw, so that none of it can be missing.
struct seen {
  std::size_t found = 0, failed = 0, late = 0, stopped = 0, second = 0, hung_up = 0;
};

// Two servers of which each does something else with each question, connections that die, and
// lookups that begin at any time and are stopped at any time. Then all is well again.
task<void> evening(lab& in, random::generator& dice, seen& all) {
  std::size_t most_open = 0;
  std::array<io::cancel_source, 60> stops;
  for (io::cancel_source& stop : stops) {
    const bool impatient = dice.below(4) == 0;
    in.start("name" + std::to_string(dice.below(20)) + ".example",
             impatient ? milliseconds(dice.below(3000)) : seconds(100), stop.token());
    co_await in.sleep(milliseconds(dice.below(3) == 0 ? dice.below(4000) : dice.below(20)));
    if (dice.below(8) == 0)
      stops[dice.below(60)].request_cancel();
    if (dice.below(10) == 0 && in.first.connections != 0)
      in.first.dead.insert(in.first.connections - 1);
    if (dice.below(30) == 0)
      in.lines.forget();
    most_open = std::max(most_open, in.first.open);
  }
  co_await in.sleep(seconds(21)); // no lookup takes longer: three waits for each server
  for (const ending& each : in.ends) {
    REQUIRE(each.code.has_value());
    CHECK(each.took <= milliseconds(20'001));
    all.found += each.found();
    all.failed += each.code == dns::status::server_failure;
    all.late += each.code == dns::status::timed_out;
    all.stopped += each.code == dns::status::canceled;
  }
  CHECK(most_open <= 3); // two, and one whose end has not arrived
  all.second += most_open >= 2;
  in.first.react = in.second.react = [](const question&) { return says{}; };
  co_await in.sleep(seconds(31));
  CHECK_EQ(in.first.open + in.second.open, 0u);
  CHECK((co_await in.ask("well.example")).found());
  CHECK(in.lines.trouble() == nullptr);
}

} // namespace

TEST_CASE("dns kept: whatever two servers do, each lookup ends in its time, and afterwards all is "
          "well again") {
  seen all;
  for (std::uint64_t seed = 1; seed <= 300; ++seed) {
    random::generator dice{{seed, 5}};
    lab here({.seed = seed, .in_pieces = seed % 2 == 0});
    here.two_servers();
    const auto any = [&](const question&) {
      switch (dice.below(12)) {
      case 0:
        return says{.after = never};
      case 1:
        ++all.hung_up;
        return says{.hangs_up = true};
      case 2:
        return says{.id_off_by = 1};
      case 3:
        return says{.how = reply::server_failure};
      case 4:
        return says{.at_least = 3000};
      default:
        return says{.after = milliseconds(dice.below(3) == 0 ? dice.below(6000) : dice.below(50))};
      }
    };
    here.first.react = here.second.react = any;
    here.takes = milliseconds(dice.below(2) == 0 ? 0 : dice.below(3000));
    here.run(evening(here, dice, all));
  }
  CHECK(all.found > 1000);
  CHECK(all.failed > 100);
  CHECK(all.late > 100);
  CHECK(all.stopped > 100);
  CHECK(all.second > 30);
  CHECK(all.hung_up > 100);
}
