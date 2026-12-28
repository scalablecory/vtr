// sim::search and sim::test_bench: where a search stops and what it says there, the rules that
// hold unasked, the checks of the harness as rules, what ends the program, and the weather.
#include <algorithm>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/buffers.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using time::milliseconds;
using time::seconds;

// ThreadSanitizer alone asks for this: the children of panics_with make threads, and are
// forked beside those of broken runs.
extern "C" const char* __tsan_default_options();
extern "C" const char* __tsan_default_options() { return "die_after_fork=0"; }

namespace {

// As testing::panics_with, with the same line ends on Windows.
template <class F>
std::pair<bool, std::string> dies(F call) {
  auto [aborted, text] = testing::panics_with(call);
  std::erase(text, '\r');
  return {aborted, std::move(text)};
}

bool holds(const std::string& text, const std::string& part) {
  if (text.find(part) != std::string::npos)
    return true;
  std::fprintf(stderr, "no \"%s\" in:\n%s\n", part.c_str(), text.c_str());
  return false;
}
std::size_t count(const std::string& text, const std::string& part) {
  std::size_t n = 0;
  for (std::size_t at = 0; (at = text.find(part, at)) != std::string::npos; ++at)
    ++n;
  return n;
}
template <class Pool>
lease written(Pool& pool, std::string_view text) {
  lease paper = pool.try_acquire();
  std::memcpy(paper.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  return paper;
}
void set_seed(const char* seed) {
#ifdef _WIN32
  _putenv_s("VTR_SEED", seed);
#else
  setenv("VTR_SEED", seed, 1);
#endif
}

// One sends `messages`, a second apart, and one hears them until it is told to stop.
struct club {
  explicit club(sim::test_bench& b) : bench(b), sender(b.socket("Ann")), hearer(b.socket("Bob")) {}
  sim::test_bench& bench;
  sim::datagram_socket sender, hearer;
  paged_buffer_pool<> pool{100};
  int heard = 0;

  task<void> send(int messages, std::string_view text = "hello") {
    for (int i = 0; i < messages; ++i) {
      if (i != 0)
        co_await bench.loop.sleep_for(seconds(1));
      (void)co_await sender.send_to(written(pool, text), hearer.local_endpoint());
    }
  }
  task<void> hear() {
    while (!bench.closing().requested())
      if ((co_await hearer.receive_from(pool.try_acquire(), bench.closing())).status)
        ++heard;
  }
  void run(int messages, std::string_view text = "hello") {
    bench.start("hear", hear());
    bench.run(send(messages, text));
  }
};

void quiet_talk(sim::test_bench& bench) {
  club c(bench);
  c.run(2);
  bench.must(c.heard == 2, "both arrive: {}", c.heard);
}
void lossy_talk(sim::test_bench& bench) {
  bench.network().config() = {.latency = milliseconds(5), .loss = 0.3};
  club c(bench);
  c.run(3);
  bench.must(c.heard == 3, "all of them arrive: {} of {}", c.heard, 3);
}

task<void> nothing() { co_return; }
task<void> for_ever(exec::executor& ex) {
  for (;;)
    co_await ex.sleep_for(seconds(1));
}
task<void> round_and_round(exec::executor& ex) {
  for (;;)
    co_await ex.yield();
}

} // namespace

TEST_CASE("search: a good search says how many runs differ, and what the weather did") {
  const auto quiet = sim::search(20, quiet_talk);
  CHECK(bool(quiet));
  CHECK_EQ(quiet.runs, 20u);
  CHECK_EQ(quiet.different, 1u);
  CHECK_EQ(quiet.seen.messages, 40u);
  CHECK_EQ(quiet.seen.lost + quiet.seen.twice + quiet.seen.overtaken + quiet.seen.damaged, 0u);

  const auto foul = sim::search(50, [](sim::test_bench& bench) {
    bench.network().config() = {
        .latency = milliseconds(5), .jitter = seconds(3), .loss = 0.2, .duplicate = 0.2};
    club c(bench);
    c.run(3);
  });
  CHECK(bool(foul));
  CHECK(foul.different > 40u); // in a few all three are lost
  CHECK(foul.different < 50u);
  CHECK_EQ(foul.seen.messages, 150u);
  CHECK(foul.seen.lost > 10u && foul.seen.lost < 60u);
  CHECK(foul.seen.twice > 10u && foul.seen.twice < 60u);
  CHECK(foul.seen.overtaken > 10u && foul.seen.overtaken < 100u);
}

TEST_CASE("search: it stops at the first bad seed, and that seed alone is bad again") {
  // The first bad one by a world of the same weather and no search.
  std::uint64_t first = 0;
  int runs = 0;
  const auto found = sim::search(
      1000,
      [](sim::test_bench& bench, const auto& ran) {
        ++ran.get();
        lossy_talk(bench);
      },
      std::ref(runs));
  REQUIRE(!found);
  first = found.broken_seed;
  CHECK_EQ(found.runs, first);
  CHECK_EQ(static_cast<std::uint64_t>(runs), first);
  CHECK(bool(sim::search(first - 1, lossy_talk)));
  CHECK(holds(found.broken_rule, "all of them arrive: "));
  CHECK(holds(found.broken_rule, " of 3"));

  const auto again = sim::search(1000, lossy_talk);
  CHECK_EQ(again.broken_seed, first);
  CHECK(again.story == found.story);
}

TEST_CASE("search: the story has each message, who sent it and what became of it") {
  const auto found = sim::search(1, [](sim::test_bench& bench) {
    bench.network().config().latency = milliseconds(5);
    club c(bench);
    bench.after(milliseconds(500), "the cable is out", [&] { bench.network().config().loss = 1; });
    bench.after(milliseconds(1500), "two of each",
                [&] { bench.network().config() = {.latency = milliseconds(7), .duplicate = 1}; });
    bench.note("seed {}, {} on the way, byte {}, {}, {}, {}", bench.seed(), milliseconds(5),
               std::byte{0xa}, true, 0.5, c.hearer.local_endpoint());
    c.run(3);
    bench.must(false, "never", 7);
  });
  CHECK(found.story ==
        "seed 1 breaks the rule \"never 7\"\n"
        "    0.000 s  seed 1, 0.005 s on the way, byte 0a, true, 0.5, 10.0.0.2:7000\n"
        "    0.000 s  Ann -> Bob  \"hello\"  arrives at 0.005 s\n"
        "    0.500 s  the cable is out\n"
        "    1.000 s  Ann -> Bob  \"hello\"  LOST\n"
        "    1.500 s  two of each\n"
        "    2.000 s  Ann -> Bob  \"hello\"  arrives TWICE, at 2.007 s and 2.007 s\n"
        "    2.007 s  closing() is told\n"
        "    2.007 s  the rule is broken\n"
        "Again: VTR_SEED=1\n");
}

TEST_CASE("search: a message that arrives before an earlier one is told so, and counted") {
  const auto found = sim::search(1, [](sim::test_bench& bench) {
    bench.network().config().latency = seconds(3);
    club c(bench);
    bench.after(milliseconds(500), "faster", [&] { bench.network().config().latency = {}; });
    c.run(2);
    bench.must(false, "never");
  });
  CHECK(holds(found.story, "    0.000 s  Ann -> Bob  \"hello\"  arrives at 3.000 s\n"));
  CHECK(holds(found.story,
              "    1.000 s  Ann -> Bob  \"hello\"  arrives at 1.000 s, BEFORE an earlier one\n"));
}

TEST_CASE("search: a long story keeps its last lines, and the notes among those before") {
  const auto found = sim::search(1, [](sim::test_bench& bench) {
    club c(bench);
    bench.note("early");
    bench.explain(
        [n = 0](std::span<const std::byte>) mutable { return "no " + std::to_string(n++); });
    c.run(100);
    bench.must(false, "never");
  });
  CHECK(holds(found.story, "0.000 s  early\n              ... 80 lines ...\n   80.000 s  Ann"));
  CHECK_EQ(count(found.story, "Ann -> Bob"), 20u);
  CHECK(holds(found.story, "\nThe whole story: VTR_SEED=1\n"));

  const auto notes = sim::search(1, [](sim::test_bench& bench) {
    for (int i = 0; i < 21; ++i)
      bench.note("note {}", i);
    bench.must(false, "never");
  });
  CHECK(holds(notes.story, "              ... 1 line ...\n    0.000 s  note 1\n"));
}

TEST_CASE("search: bytes are told as text, as numbers or as the test says") {
  const auto told = [](std::string text, bool own) {
    return sim::search(
               1,
               [](sim::test_bench& bench, const std::string& what, bool explains) {
                 if (explains)
                   bench.explain([](std::span<const std::byte> bytes) {
                     return bytes[0] == std::byte{1} ? "question " + std::to_string(bytes.size())
                                                     : "";
                   });
                 club c(bench);
                 c.run(1, what);
                 bench.must(false, "never");
               },
               std::move(text), own)
        .story;
  };
  CHECK(holds(told("GET /\r\nmore", false), "Ann -> Bob  \"GET /...\"  arrives"));
  CHECK(holds(told(std::string("\0\xff", 2), false), "Bob  2 bytes: 00 ff  arrives"));
  CHECK(holds(told(std::string(1, '\7'), false), "Bob  1 byte: 07  arrives"));
  CHECK(holds(told("xxxxxxxxxxxxx", false),
              "Bob  13 bytes: 78 78 78 78 78 78 78 78 78 78 78 78 ...  arrives"));
  CHECK(holds(told("", false), "Bob  nothing in it  arrives"));
  CHECK(holds(told(std::string(60, 'a') + "b", false), "Bob  61 bytes: 61"));
  CHECK(holds(told("b" + std::string(60, 'a'), false), "\"b" + std::string(47, 'a') + "...\""));
  CHECK(holds(told("\1ab", true), "Bob  question 3  arrives"));
  CHECK(holds(told("ab", true), "Bob  \"ab\"  arrives"));
}

TEST_CASE("search: a task that waits for what can never come breaks a rule that nobody wrote") {
  const auto found = sim::search(3, [](sim::test_bench& bench) {
    club c(bench);
    bench.run([](club& in) -> task<void> {
      (void)co_await in.sender.receive_from(in.pool.try_acquire());
    }(c));
  });
  CHECK_EQ(found.broken_seed, 1u);
  CHECK(holds(found.story,
              "breaks the rule \"it ends; it waits, and nothing can happen any more\"\n"
              "    0.000 s  still waits: receive_from on the socket at 10.0.0.1:7000, "
              "since 0.000000 s\n"));
}

TEST_CASE("search: so does one that goes round while the clock stands, or ends too late") {
  const auto spins =
      sim::search(1, [](sim::test_bench& bench) { bench.run(round_and_round(bench.loop)); });
  CHECK(holds(spins.broken_rule, "goes round and round, and the clock stands still"));
  const auto late = sim::search(1, [](sim::test_bench& bench) {
    bench.limit = seconds(90);
    bench.run(for_ever(bench.loop));
  });
  CHECK(holds(late.broken_rule, "it ends; it has not in 90.000 s"));
  CHECK(holds(late.story, "\n   90.000 s  the rule is broken\n"));
}

TEST_CASE("test bench: try_run says how a task came out") {
  using end = sim::test_bench::end;
  const auto how = [](auto make) {
    end out{};
    // It ends with a broken rule, for a task that has not ended must stay.
    const auto found = sim::search(
        1,
        [](sim::test_bench& bench, const auto& maker, const auto& to) {
          to.get() = bench.try_run(maker(bench), seconds(5));
          bench.must(false, "it stays");
        },
        make, std::ref(out));
    CHECK_EQ(found.broken_rule, "it stays");
    return out;
  };
  CHECK(how([](sim::test_bench&) { return nothing(); }) == end::done);
  CHECK(how([](sim::test_bench& b) { return for_ever(b.loop); }) == end::late);
  CHECK(how([](sim::test_bench& b) { return round_and_round(b.loop); }) == end::spinning);
  CHECK(how([](sim::test_bench&) -> task<void> { co_await std::suspend_always{}; }) == end::stuck);
}

TEST_CASE("search: a started task that does not end when closing() is told is a broken rule") {
  const auto stuck = sim::search(1, [](sim::test_bench& bench) {
    club c(bench);
    bench.start("deaf", [](club& in) -> task<void> {
      (void)co_await in.hearer.receive_from(in.pool.try_acquire());
    }(c));
    bench.run(nothing());
  });
  CHECK(holds(stuck.broken_rule, "every started task ends when closing() is told; one waits"));
  const auto late = sim::search(1, [](sim::test_bench& bench) {
    bench.start("goes on", for_ever(bench.loop));
    bench.run(nothing());
  });
  CHECK(holds(late.broken_rule, "closing() is told; one has not in 86400.000 s"));
}

TEST_CASE("test bench: what is on its way when the task ends still arrives, before closing()") {
  CHECK(bool(sim::search(1, [](sim::test_bench& bench) {
    bench.network().config().latency = seconds(50);
    club c(bench);
    c.run(1);
    bench.must(c.heard == 1, "it is heard: {}", c.heard);
  })));
  // An event that the test itself has planned for later does not hold the end back.
  CHECK(bool(sim::search(1, [](sim::test_bench& bench) {
    bench.after(seconds(5), "too late", [] {});
    bench.run(nothing());
    bench.must(bench.world.now() == time::instant{}, "it ends at once");
  })));
  // One that never comes to rest is waited for a minute.
  CHECK(bool(sim::search(1, [](sim::test_bench& bench) {
    bench.network().config().latency = seconds(3);
    club c(bench);
    bench.start("talks on", [](club& in) -> task<void> {
      while (!in.bench.closing().requested()) {
        (void)co_await in.sender.send_to(written(in.pool, "?"), in.hearer.local_endpoint());
        co_await in.bench.loop.sleep_for(seconds(1), in.bench.closing());
      }
    }(c));
    c.bench.run(nothing());
    bench.must(bench.world.now() == time::instant{} + seconds(60), "a minute");
  })));
}

TEST_CASE("test bench: run comes once and last, and a test without it is told so") {
  const auto twice = sim::search(1, [](sim::test_bench& bench) {
    bench.run(nothing());
    bench.run(nothing());
  });
  CHECK(holds(twice.broken_rule, "run() comes once, at the end; run_first() is for"));
  const auto after = sim::search(1, [](sim::test_bench& bench) {
    bench.run(nothing());
    bench.start("late", nothing());
  });
  CHECK(holds(after.broken_rule, "start() comes before run()"));
  const auto without = sim::search(1, [](sim::test_bench& bench) {
    bench.run_first(nothing());
    bench.start("alone", for_ever(bench.loop));
  });
  CHECK(holds(without.broken_rule, "the test calls run(), or its tasks run on without it"));
  CHECK(bool(sim::search(1, [](sim::test_bench& bench) {
    bench.run_first(nothing());
    bench.run_first(nothing());
  })));
}

TEST_CASE("search: a pool that is destroyed under running tasks is no leak, and the text says so") {
  const auto [aborted, text] = dies([] {
    (void)sim::search(5, [](sim::test_bench& bench) {
      club c(bench);
      bench.start("hear", c.hear());
      bench.run_first(c.send(1));
    });
  });
  CHECK(aborted);
  CHECK(holds(text, "live_bytes == 0"));
  CHECK(holds(text, "\nin the run of seed 1: VTR_SEED=1\n"
                    "run() was still to come, so its tasks had not ended: what they hold is no "
                    "leak.\n"));
}

TEST_CASE("test bench: when() acts once, always() is asked at each turn, both until run returns") {
  int acted = 0;
  const auto good = sim::search(
      10,
      [](sim::test_bench& bench, const auto& times) {
        club c(bench);
        bench.when([&] { return c.heard == 2; }, "two are heard", [&] { ++times.get(); });
        bench.when([&] { return c.heard == 9; }, "nine are heard", [] {});
        bench.always([&] { return c.heard < 4; }, "never four");
        c.run(3);
      },
      std::ref(acted));
  CHECK(bool(good));
  CHECK_EQ(acted, 10);
  const auto bad = sim::search(1, [](sim::test_bench& bench) {
    club c(bench);
    bench.always([&] { return c.heard < 2; }, "never two");
    c.run(5);
  });
  CHECK(holds(bad.story, "\"never two\""));
  CHECK_EQ(count(bad.story, "Ann -> Bob"), 2u); // it broke there, and not at the end
}

TEST_CASE("search: a run in which something comes at another moment is another run") {
  const auto moments = [](time::duration step) {
    return sim::search(
        40,
        [](sim::test_bench& bench, time::duration each) {
          int steps = 0;
          const int at =
              200 * static_cast<int>(bench.dice().below(4)); // some turns of the loop apart
          bench.when([&] { return steps > at; }, "now", [] {});
          bench.run([](exec::executor& ex, int& n, time::duration sleep) -> task<void> {
            for (; n < 1000; ++n)
              if (sleep.ns == 0)
                co_await ex.yield();
              else
                co_await ex.sleep_for(sleep);
          }(bench.loop, steps, each));
        },
        step);
  };
  CHECK_EQ(moments(milliseconds(1)).different, 4u);
  CHECK_EQ(moments({}).different, 4u); // all at one time
  CHECK_EQ(sim::search(40,
                       [](sim::test_bench& bench) {
                         bench.after(seconds(static_cast<std::int64_t>(bench.dice().below(2))),
                                     "now", [] {});
                         bench.run([](exec::executor& ex) -> task<void> {
                           co_await ex.sleep_for(seconds(5));
                         }(bench.loop));
                       })
               .different,
           2u);
}

// --- the harness

TEST_CASE("search: a CHECK, CHECK_EQ or REQUIRE that fails in a run is a broken rule") {
  const std::size_t failures = testing::failures();
  const auto check = sim::search(5, [](sim::test_bench& bench) { CHECK(bench.seed() < 3); });
  CHECK_EQ(check.broken_seed, 3u);
  CHECK(holds(check.broken_rule, "bench.seed() < 3 (simulation_search_test.cpp:"));
  const auto equal = sim::search(5, [](sim::test_bench& bench) { CHECK_EQ(bench.seed(), 1u); });
  CHECK(holds(equal.broken_rule, "bench.seed() == 1u: 2 vs 1 (simulation_search_test.cpp:"));
  const auto texts =
      sim::search(5, [](sim::test_bench&) { CHECK_EQ("this", std::string("that")); });
  CHECK(holds(texts.broken_rule, ": \"this\" vs \"that\" ("));
  bool after = false;
  const auto require = sim::search(
      5,
      [](sim::test_bench& bench, const auto& went_on) {
        REQUIRE(bench.seed() < 2);
        went_on.get() = bench.seed() > 1;
      },
      std::ref(after));
  CHECK_EQ(require.broken_seed, 2u);
  CHECK(!after);
  CHECK_EQ(testing::failures(), failures); // the search's result is what the case checks
}

TEST_CASE("search: SKIP in a run is refused by name") {
  const auto found = sim::search(5, [](sim::test_bench&) { SKIP("no radio"); });
  CHECK(holds(found.broken_rule, "says SKIP before its search: no radio"));
}

TEST_CASE("search: after a search a check that fails is the harness's again") {
  CHECK(bool(sim::search(1, quiet_talk)));
  CHECK(!sim::search(1, [](sim::test_bench& bench) { bench.must(false, "never"); }));
  const auto [aborted, text] = dies([] {
    CHECK(false);
    std::abort();
  });
  CHECK(aborted);
  CHECK(holds(text, "check failed: false"));
  CHECK_EQ(count(text, "in the run of seed"), 0u);
}

// --- what ends the program

TEST_CASE("search: a panic in a run ends the program, and says the seed after its text") {
  const auto [aborted, text] = dies([] {
    (void)sim::search(2000, [](sim::test_bench& bench) { VTR_ASSERT(bench.seed() != 1207); });
  });
  CHECK(aborted);
  CHECK(holds(text, "bench.seed() != 1207"));
  CHECK(holds(text, ")\nin the run of seed 1207: VTR_SEED=1207\n"));
  CHECK_EQ(count(text, "still to come"), 0u);
}

extern "C" void own_handler(int) {
  std::fputs("mine\n", stderr);
  testing::exit_child(3);
}
TEST_CASE("search: the handler of SIGABRT from before is called after it, and is back afterwards") {
  const auto text_of = [](auto call) {
    return dies([&call] {
             std::signal(SIGABRT, own_handler);
             call();
           })
        .second;
  };
  const auto within = text_of([] { (void)sim::search(1, [](sim::test_bench&) { std::abort(); }); });
  CHECK_EQ(within, "in the run of seed 1: VTR_SEED=1\nmine\n");
  const auto after = text_of([] {
    (void)sim::search(1, [](sim::test_bench&) {});
    (void)sim::search(1, [](sim::test_bench& bench) { bench.must(false, "never"); });
    std::abort();
  });
  CHECK_EQ(after, "mine\n");
}

TEST_CASE("search: an exception that leaves the test ends the program with its own text") {
  const auto [aborted, text] = dies([] {
    (void)sim::search(1, [](sim::test_bench& bench) {
      club c(bench); // its pool must not be destroyed first, below a task that uses it
      bench.start("hear", c.hear());
      bench.run_first(nothing());
      if (bench.seed() == 1)
        throw std::string("nobody's");
    });
  });
  CHECK(aborted);
  CHECK_EQ(count(text, "live_bytes"), 0u);
  CHECK(holds(text, "in the run of seed 1: "));
}

TEST_CASE("search: one at a time, and none within another's run") {
  const auto [aborted, text] = dies(
      [] { (void)sim::search(1, [](sim::test_bench&) { (void)sim::search(1, quiet_talk); }); });
  CHECK(aborted);
  CHECK(holds(text, "another search is under way"));
}

TEST_CASE("test bench: outside a search a broken rule tells its story and ends the program") {
  const auto [aborted, text] = dies([] {
    sim::test_bench bench(9);
    lossy_talk(bench);
    bench.must(false, "never");
  });
  CHECK(aborted);
  CHECK(holds(text, "seed 9 breaks the rule \""));
  CHECK(holds(text, "Ann -> Bob"));
}

TEST_CASE("search: a good search leaves nothing, a bad one its last run alone") {
  const auto held = std::make_shared<int>(0);
  const auto bench_with = [](std::uint64_t bad) {
    return [bad](sim::test_bench& bench, const std::shared_ptr<int>& what) {
      const std::shared_ptr<int> mine = what;
      bench.must(bench.seed() != bad, "never");
    };
  };
  CHECK(bool(sim::search(5, bench_with(0), held)));
  CHECK_EQ(held.use_count(), 1);
  CHECK(!sim::search(5, bench_with(3), held));
  CHECK_EQ(held.use_count(), 3); // the search's own, and that of the run that stays
}

// --- VTR_SEED

TEST_CASE("search: with VTR_SEED one seed is run, its whole story is told, and it says so") {
  const auto [kept, text] = dies([] {
    set_seed("77");
    const auto found = sim::search(5, [](sim::test_bench& bench) {
      club c(bench);
      c.run(100);
      bench.must(bench.seed() != 77, "not this one");
    });
    std::fprintf(stderr, "%d runs, seed %d\n%s", int(found.runs), int(found.broken_seed),
                 found.story.c_str());
    std::abort();
  });
  CHECK(kept);
  CHECK(holds(text, "1 runs, seed 77\n"));
  CHECK_EQ(count(text, "Ann -> Bob"), 100u);
  CHECK_EQ(count(text, "VTR_SEED"), 0u); // no advice to do what was just done
}

// --- the weather

TEST_CASE("test bench: any_weather has each fault in about half of the runs, within its bounds") {
  int late = 0, lossy = 0, twice = 0, calm = 0;
  double worst_loss = 0;
  for (std::uint64_t seed = 1; seed <= 1000; ++seed) {
    sim::test_bench bench(seed);
    const std::uint64_t untouched = sim::rng(seed).next();
    const sim::datagram_config w = bench.any_weather();
    CHECK_EQ(bench.world.random().next(), untouched); // no draw of the world's
    CHECK(w.latency >= milliseconds(1) && w.latency < milliseconds(200));
    CHECK(w.jitter >= time::duration{} && w.jitter < seconds(2));
    CHECK(w.loss <= 0.4 && w.duplicate <= 0.3);
    late += w.jitter.ns != 0;
    lossy += w.loss != 0;
    twice += w.duplicate != 0;
    calm += w.jitter.ns == 0 && w.loss == 0 && w.duplicate == 0;
    worst_loss = std::max(worst_loss, w.loss);
  }
  for (const int half : {late, lossy, twice})
    CHECK(half > 430 && half < 570);
  CHECK(calm > 80 && calm < 180);
  CHECK(worst_loss > 0.38);
}

TEST_CASE("trial: between() is the seed's choice, from its first bound up to the second") {
  sim::trial one(5), same(5), other(6);
  const auto chosen = one.between(seconds(3), seconds(4));
  CHECK(chosen == same.between(seconds(3), seconds(4)));
  CHECK(chosen != other.between(seconds(3), seconds(4)));
  CHECK(chosen >= seconds(3) && chosen < seconds(4));
  CHECK(one.between(seconds(3), seconds(3)) == seconds(3));
}

TEST_CASE("buffers: a pool that is out lends nothing, though it has free ones, and counts") {
  sim::buffers pool(100);
  {
    const lease kept = pool.try_acquire();
    CHECK(!kept.empty() || kept.capacity() > 0);
    pool.out = true;
    CHECK(!pool.try_acquire());
    CHECK(!pool.try_acquire());
    CHECK_EQ(pool.refused(), 2u);
    CHECK_EQ(pool.in_use(), 1u);
  }
  CHECK_EQ(pool.in_use(), 0u);
  CHECK(!pool.try_acquire());
  pool.out = false;
  CHECK(bool(pool.try_acquire(10)));
  CHECK_EQ(pool.refused(), 3u);
}
