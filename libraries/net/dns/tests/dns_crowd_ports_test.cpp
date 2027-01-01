// The ports and the pace of many lookups through one machine_resolver when servers are slow and
// sockets few: how old a port is that still takes questions, how many are open, who learns of
// them, and what a question does while it stands in line to be asked again.
#include "crowd.hpp"

using namespace crowds;

namespace {
constexpr auto silent = dns::testing::server_script::reply::silent;

// Five names a second for three minutes, and forty more at once each twenty seconds, of `servers`
// that say nothing.
task<void> slow_minutes(crowd& in, std::size_t servers) {
  const std::array all{server, nobody, third};
  in.names.take_servers(std::span(all).first(servers));
  int next = 0;
  for (int i = 0; i < 900; ++i) {
    for (int k = 0; k < (i % 100 == 50 ? 40 : 1); ++k)
      in.start(std::format("name{}.test", next++));
    (void)co_await in.bench.loop.sleep_for(milliseconds(200));
  }
  (void)co_await in.bench.loop.sleep_for(seconds(40));
}
template <class Names>
task<void> look_up_plainly(Names& names, const char* name, std::optional<status>& end) {
  const dns::result found = co_await names.resolve(name, dns::type_a, io::cancel_token{});
  end = found.code;
}
template <class Names>
task<void> look_up_two(crowd& in, Names& names, std::array<std::optional<status>, 2>& ends) {
  in.bench.loop.spawn(look_up_plainly(names, "first.test", ends[0])); // it reads, with one buffer
  (void)co_await in.bench.loop.sleep_for(milliseconds(1));
  in.bench.loop.spawn(look_up_plainly(names, "second.test", ends[1])); // its answer lies in that
  (void)co_await in.bench.loop.sleep_for(seconds(1)); // one, and the first has taken the other
}
struct one_a_second {
  static constexpr std::int64_t burst = 1;
  static constexpr duration gap = seconds(1);
};
// The first name's second asking, at 2 s, has to wait for 0.9 s, and its answer comes meanwhile,
// into the last buffer.
template <class Names>
task<void> wait_behind_another(crowd& in, Names& names, buffer_pool& few,
                               std::array<std::optional<status>, 2>& ends) {
  in.bench.loop.spawn(look_up_plainly(names, "first.test", ends[0]));
  (void)co_await in.bench.loop.sleep_for(milliseconds(1900));
  in.bench.loop.spawn(look_up_plainly(names, "second.test", ends[1]));
  (void)co_await in.bench.loop.sleep_for(milliseconds(200));
  const vtr::lease taken = few.try_acquire();
  REQUIRE(!taken.empty());
  CHECK(few.try_acquire().empty()); // the first lookup listens with the other one
  (void)co_await in.bench.loop.sleep_for(seconds(20));
}
// The first name's second asking stands in line from 2 s to 2.9 s and reads meanwhile. Then the
// card is full for two seconds. The second name's answer comes at 3.4 s, and the first one's at 3
// s, if it has any; each lookup has ended then, or not.
template <class Names>
task<void> wait_for_room(crowd& in, Names& names, bool first_has_one,
                         std::array<std::optional<status>, 2>& ends) {
  in.bench.loop.spawn(look_up_plainly(names, "first.test", ends[0]));
  (void)co_await in.bench.loop.sleep_for(milliseconds(1900));
  in.bench.loop.spawn(look_up_plainly(names, "second.test", ends[1]));
  (void)co_await in.bench.loop.sleep_for(milliseconds(600));
  const auto sends = in.sockets.sends;
  in.sockets.full = true;
  (void)co_await in.bench.loop.sleep_for(milliseconds(510));
  CHECK(in.sockets.sends > sends); // it has been refused
  CHECK_EQ(ends[0] == status::ok, first_has_one);
  (void)co_await in.bench.loop.sleep_for(milliseconds(400));
  CHECK(ends[1] == status::ok);
  (void)co_await in.bench.loop.sleep_for(milliseconds(1090));
  in.sockets.full = false;
  (void)co_await in.bench.loop.sleep_for(seconds(20));
}
struct scarcity {
  std::size_t sockets, ports, servers;
  duration oldest; // a port that takes a question is younger
};
} // namespace

TEST_CASE("dns crowd: under slow servers for minutes no port takes questions for long, and there "
          "is always a socket for the rest") {
  // The questions' way to the server and the pace are in the last 100 ms of each bound.
  for (const scarcity& now : {
           scarcity{16, 12, 1, milliseconds(2100)}, scarcity{1000, 12, 1, milliseconds(2100)},
           scarcity{16, 12, 2, milliseconds(2100)}, scarcity{16, 12, 3, milliseconds(3440)},
           scarcity{8, 4, 1, milliseconds(3440)}, scarcity{8, 4, 2, milliseconds(10100)},
           scarcity{4, 12, 1, milliseconds(12100)}, // fewer than it was told
       }) {
    crowd in(now.ports);
    in.sockets.limit = now.sockets;
    in.script.mode = silent;
    in.start_server(nobody);
    in.start_server(third);
    in.run(slow_minutes(in, now.servers));
    CHECK(in.sockets.most_open <= now.ports);
    CHECK(in.oldest_port_joined() < now.oldest);
    CHECK_EQ(in.ports_seen_by_two(), 0u);
    CHECK_EQ(in.sockets.open_now, 0u);
    // Nobody was refused for it.
    for (const ending& each : in.ends)
      CHECK(each.code == status::timed_out);
  }
}

TEST_CASE("dns crowd: a port takes questions no longer when so many slow names come that their "
          "questions stand in line for seconds") {
  // The last has fewer sockets than it was told.
  for (const scarcity& now :
       {scarcity{16, 12, 1, milliseconds(2100)}, scarcity{16, 12, 3, milliseconds(3440)},
        scarcity{4, 12, 1, milliseconds(12100)}}) {
    crowd in(now.ports);
    in.sockets.limit = now.sockets;
    in.script.mode = silent;
    in.start_server(nobody);
    in.start_server(third);
    in.run([](crowd& on, std::size_t count) -> task<void> {
      const std::array all{server, nobody, third};
      on.names.take_servers(std::span(all).first(count));
      // 1,500 a second; each is asked up to three times. With 16 s of them the line is so long
      // that all the ports are open.
      for (int i = 0; i < (count == 1 ? 24'000 : 12'000); ++i) {
        on.start(std::format("name{}.test", i));
        if (i % 300 == 299)
          (void)co_await on.bench.loop.sleep_for(milliseconds(200));
      }
      (void)co_await on.bench.loop.sleep_for(seconds(120));
    }(in, now.servers));
    CHECK(in.sockets.most_open <= 12u);
    CHECK(now.servers != 1 || in.sockets.most_open == std::min(now.sockets, now.ports));
    CHECK(in.oldest_port_joined() < now.oldest);
    CHECK_EQ(in.ports_seen_by_two(), 0u);
    CHECK_EQ(in.sockets.open_now, 0u);
    // They did stand in line: the last lookups took longer than the servers' own time.
    CHECK(in.ends.back().took > seconds(15));
  }
}

TEST_CASE(
    "dns crowd: ten names at once have six ports to themselves with one server, and share one "
    "with three, whose other ports are kept back") {
  for (const std::size_t servers : {1uz, 3uz}) {
    crowd in(12);
    in.run([](crowd& on, std::size_t count) -> task<void> {
      const std::array all{server, nobody, third};
      on.names.take_servers(std::span(all).first(count));
      for (int i = 0; i < 10; ++i)
        on.start(std::format("name{}.test", i));
      (void)co_await on.bench.loop.sleep_for(seconds(1));
    }(in, servers));
    CHECK_EQ(in.found(), 10u);
    CHECK_EQ(in.sockets.opened, servers == 1 ? 6u : 1u); // the other four join them
  }
}

TEST_CASE("dns crowd: with a single socket the questions to two servers share its port, and all "
          "are answered") {
  crowd in(1);
  in.start_server(nobody);
  in.react = [](const seen_query& query) {
    reaction how;
    how.script.any_other = address;
    how.script.mode = query.to == server ? silent : how.script.mode;
    how.delay = milliseconds(300);
    return how;
  };
  in.run([](crowd& on) -> task<void> {
    const std::array both{server, nobody};
    on.names.take_servers(both);
    for (int i = 0; i < 40; ++i) {
      on.start(std::format("name{}.test", i));
      (void)co_await on.bench.loop.sleep_for(milliseconds(100));
    }
    (void)co_await on.bench.loop.sleep_for(seconds(20));
  }(in));
  CHECK_EQ(in.found(), 40u);
  CHECK_EQ(in.sockets.most_open, 1u);
  CHECK(in.ports_seen_by_two() > 0);
}

TEST_CASE("dns crowd: a question that stands in line to be asked again takes the answer that comes "
          "meanwhile, and is not asked again") {
  crowd in(12);
  in.delay = milliseconds(2100);
  in.run([](crowd& on) -> task<void> {
    for (int i = 0; i < 20; ++i)
      on.start(std::format("early{}.test", i));
    (void)co_await on.bench.loop.sleep_for(milliseconds(1990));
    for (int i = 0; i < 1000; ++i) // the line is half a second long when the first ask again
      on.start(std::format("late{}.test", i));
    (void)co_await on.bench.loop.sleep_for(seconds(20));
  }(in));
  CHECK_EQ(in.found(), 1020u);
  for (std::size_t i = 0; i < 20; ++i)
    CHECK(in.ends[i].took == milliseconds(2102));
  CHECK_EQ(std::ranges::count_if(in.queries,
                                 [](const seen_query& each) { return each.name.starts_with('e'); }),
           20);
  CHECK_EQ(in.sockets.sends, in.queries.size()); // nor does one leave from a socket that sends
                                                 // in the call
}

TEST_CASE("dns crowd: a crowd of a server that takes 7 or 9 s is answered, though its questions "
          "stand in line to be asked again") {
  for (const auto& [takes, sockets] : {std::pair{7000, 16uz}, {9000, 16uz}, {9000, 1uz}}) {
    crowd in(12);
    in.sockets.limit = sockets;
    in.delay = milliseconds(takes);
    in.run([](crowd& on) -> task<void> {
      for (int i = 0; i < 6000; ++i) { // 1,500 a second
        on.start(std::format("name{}.test", i));
        if (i % 300 == 299)
          (void)co_await on.bench.loop.sleep_for(milliseconds(200));
      }
      (void)co_await on.bench.loop.sleep_for(seconds(40));
    }(in));
    CHECK_EQ(in.found(), 6000u);
    if (sockets == 1)
      continue;                        // the one port takes them all
    CHECK(in.sockets.most_open < 12u); // no old port had to close for another
    CHECK(in.oldest_port_joined() < milliseconds(2100));
  }
}

TEST_CASE("dns crowd: a slow server's answers count with few ports, though an old one goes on "
          "taking questions") {
  struct row {
    std::size_t ports, sockets;
    int takes;
  };
  for (const row& now :
       {row{1, 16, 2500}, row{1, 16, 5000}, row{1, 16, 9000}, row{2, 16, 9000}, row{4, 16, 9000},
        row{12, 1, 5000}, row{12, 1, 9000}, row{12, 2, 5000}, row{12, 2, 9000}, row{12, 4, 9000}}) {
    crowd in(now.ports);
    in.sockets.limit = now.sockets;
    in.delay = milliseconds(now.takes);
    in.run([](crowd& on) -> task<void> {
      for (int i = 0; i < 120; ++i) { // nothing stands in line
        on.start(std::format("name{}.test", i));
        (void)co_await on.bench.loop.sleep_for(seconds(1));
      }
      (void)co_await on.bench.loop.sleep_for(seconds(40));
    }(in));
    CHECK_EQ(in.found(), 120u);
    std::map<std::string, std::set<std::pair<std::uint16_t, std::uint16_t>>> questions;
    for (const seen_query& each : in.queries)
      questions[each.name].emplace(each.port, each.id);
    CHECK(std::ranges::all_of(questions, [](const auto& of) { return of.second.size() == 1; }));
    CHECK_EQ(in.sockets.open_now, 0u);
  }
}

TEST_CASE("dns crowd: a lookup whose answer another one has read needs no buffer to take it") {
  crowd in;
  in.react = [](const seen_query& query) {
    return reaction{.script = {.any_other = address},
                    .delay = milliseconds(query.name == "first" ? 100 : 10)};
  };
  dns::detail::shared_ports<scripted_sockets, exec::executor> places(
      scripted_sockets{&in.bench.network(), &in.sockets}, in.bench.loop, 1);
  fixed_buffer_pool<2048, 2> few;
  dns::resolver<decltype(places), exec::executor, 0> names(places, in.bench.loop, few,
                                                           {.seed = {1, 2}});
  names.set_servers(std::span(&server, 1));
  std::array<std::optional<status>, 2> ends;
  in.run(look_up_two(in, names, ends));
  CHECK(ends[0] == status::ok);
  CHECK(ends[1] == status::ok);
}

TEST_CASE("dns crowd: a question whose answer came while it stood in line needs no buffer to be "
          "asked again") {
  crowd in;
  in.delay = milliseconds(2500);
  dns::detail::shared_ports<scripted_sockets, exec::executor, one_a_second> places(
      scripted_sockets{&in.bench.network(), &in.sockets}, in.bench.loop, 1);
  fixed_buffer_pool<2048, 2> few;
  dns::resolver<decltype(places), exec::executor, 0> names(places, in.bench.loop, few,
                                                           {.seed = {1, 2}});
  names.set_servers(std::span(&server, 1));
  std::array<std::optional<status>, 2> ends;
  in.run(wait_behind_another(in, names, few, ends));
  CHECK(ends[0] == status::ok);
  CHECK_EQ(std::ranges::count(in.queries, "first", &seen_query::name), 1);
}

TEST_CASE("dns crowd: an answer that another lookup has read counts, though the time ends in the "
          "same moment") {
  crowd in(1);
  in.run([](crowd& on) -> task<void> {
    std::vector<io::cancel_source> ends(10);
    for (std::size_t i = 0; i < ends.size(); ++i)
      on.start(std::format("name{}.test", i), ends[i].token());
    // One of them reads all ten answers in one go, and the others have not run since.
    (void)co_await on.bench.loop.sleep_for(milliseconds(12));
    while (on.names.stats().answers == 0)
      co_await on.bench.loop.yield();
    CHECK(on.found() < 5);
    for (io::cancel_source& each : ends)
      each.request_cancel();
    (void)co_await on.bench.loop.sleep_for(seconds(1));
  }(in));
  CHECK_EQ(in.found(), 10u);
}

TEST_CASE("dns crowd: an answer with a question's ID and another name takes nobody's place, and a "
          "second answer does not replace the first") {
  for (const bool forged : {false, true}) {
    crowd in;
    in.forged_first = forged;
    in.another_after = !forged;
    in.run([](crowd& on) -> task<void> {
      for (int i = 0; i < 10; ++i)
        on.start(std::format("name{}.test", i));
      (void)co_await on.bench.loop.sleep_for(seconds(20));
    }(in));
    CHECK_EQ(in.found(), 10u);
    for (const ending& each : in.ends)
      CHECK(each.took == milliseconds(12));
  }
}

TEST_CASE("dns crowd: a lookup whose question cannot leave lets the others on its port read") {
  crowd in;
  in.delay = milliseconds(2500);
  in.run([](crowd& on) -> task<void> {
    on.start("first.test");
    (void)co_await on.bench.loop.sleep_for(milliseconds(1));
    on.start("second.test");
    (void)co_await on.bench.loop.sleep_for(seconds(1));
    // The second asking of the first one, which reads. It then waits for as long as it would for
    // an answer.
    on.sockets.sends_that_fail = 1;
    (void)co_await on.bench.loop.sleep_for(seconds(20));
  }(in));
  CHECK_EQ(in.found(), 2u);
  CHECK(in.ends[0].took == seconds(6));
  CHECK(in.ends[1].took == milliseconds(2502));
}

TEST_CASE(
    "dns crowd: a lookup that waits for room on the network card reads on, for itself and for "
    "the others on its port") {
  for (const bool first_has_one : {false, true}) {
    crowd in;
    in.react = [&](const seen_query& query) {
      const bool second = query.name == "second";
      reaction how{.script = {.any_other = address}, .delay = milliseconds(second ? 1500 : 3000)};
      if (!second && !first_has_one)
        how.script.mode = silent;
      return how;
    };
    dns::detail::shared_ports<scripted_sockets, exec::executor, one_a_second> places(
        scripted_sockets{&in.bench.network(), &in.sockets}, in.bench.loop, 1);
    paged_buffer_pool<> buffers(2048);
    dns::resolver<decltype(places), exec::executor, 0> names(places, in.bench.loop, buffers,
                                                             {.seed = {1, 2}});
    names.set_servers(std::span(&server, 1));
    std::array<std::optional<status>, 2> ends;
    in.run(wait_for_room(in, names, first_has_one, ends));
    CHECK(!in.sockets.two_readers);
  }
}

TEST_CASE("dns crowd: a socket that reports refused datagrams without end is given up") {
  crowd in;
  in.sockets.always_reports = true;
  in.run([](crowd& on) -> task<void> {
    on.start("www.test");
    (void)co_await on.bench.loop.sleep_for(seconds(20));
  }(in));
  CHECK(in.ends[0].code == status::timed_out);
  CHECK(in.sockets.reports >= 3u * 100);
  CHECK(in.sockets.reports <= 3u * 101);
}
