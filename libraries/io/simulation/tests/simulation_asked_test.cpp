// That sim::search never says "no rule broken" of something it did not do: each thing that a
// test asks for takes part, or the test is told that it did not. And what a report says when
// a run is not the seed's alone.
// Breaks rules on purpose, with any seeds, so `check.py done` gives it no new ones.
#include "search_fixture.hpp"

#include <coroutine>
#include <csignal>
#include <mutex>
#include <vtr/exec/run.hpp>

#ifndef _WIN32
#include <unistd.h>
#endif

using namespace vtr;
using namespace vtr::sim::tests;
using time::milliseconds;
using time::seconds;

// As in simulation_search_test.cpp.
extern "C" const char* __tsan_default_options();
extern "C" const char* __tsan_default_options() { return "die_after_fork=0"; }

namespace {

task<void> twice_now(int& n) {
  ++n;
  ++n;
  co_return;
}
task<void> twice_later(exec::executor& ex, int& n) {
  co_await ex.sleep_for(seconds(1));
  ++n;
  ++n;
}

task<void> up_and_down(exec::executor& ex, int& n) {
  n = 5;
  co_await ex.yield();
  n = 0;
}

// A source without the simulator's clock: a card slot that a task waits for.
struct slot {
  bool card = false;
  std::coroutine_handle<> waits{};
  bool poll() {
    if (!card || !waits)
      return false;
    std::exchange(waits, {}).resume();
    return true;
  }
  [[nodiscard]] bool await_ready() const noexcept { return card; }
  void await_suspend(std::coroutine_handle<> task) noexcept { waits = task; }
  void await_resume() const noexcept {}
};
task<void> until_card(slot& s) { co_await s; }

constexpr const char* not_asked = "always() and when() are asked by them alone";

} // namespace

// --- always() and when()

TEST_CASE("asked: always() sees what a task does before it first waits") {
  const auto found = sim::search(3, [](sim::test_bench& bench) {
    int n = 0;
    bench.always([&] { return n <= 1; }, "at most one");
    bench.run(twice_now(n));
  });
  CHECK_EQ(broken_seed(found), 1u);
  CHECK_EQ(found.broken_rule, "at most one");
}

TEST_CASE("asked: always() sees what the last event does") {
  const auto found = sim::search(3, [](sim::test_bench& bench) {
    int n = 0;
    bench.always([&] { return n <= 1; }, "at most one");
    bench.world.after(seconds(5), [&] { n = 2; });
    bench.run(nap(bench.loop, seconds(1)));
  });
  CHECK_EQ(found.broken_rule, "at most one");
}

TEST_CASE("asked: when() acts on the last thing that happens, and what it does is waited for") {
  bool arrived = false;
  const auto found = sim::search(
      1,
      [](sim::test_bench& bench, const auto& came) {
        bool ended = false;
        bench.when([&] { return ended; }, "one more",
                   [&] { bench.world.after(seconds(3), [&] { came.get() = true; }); });
        bench.world.after(seconds(2), [&] { ended = true; });
        bench.run(nothing());
        bench.must(bench.world.now() == time::instant{} + seconds(5), "it came");
      },
      std::ref(arrived));
  CHECK(bool(found));
  CHECK(arrived);
}

TEST_CASE(
    "asked: a test that turns the loop itself is told that always() and when() are not asked") {
  const auto always = sim::search(3, [](sim::test_bench& bench) {
    int n = 0;
    bench.always([&] { return n <= 1; }, "at most one");
    exec::run(bench.loop, twice_later(bench.loop, n), bench.world);
  });
  CHECK(holds(always.broken_rule, not_asked));
  const auto when = sim::search(3, [](sim::test_bench& bench) {
    bench.when([] { return true; }, "the plug is pulled", [] {});
    exec::run(bench.loop, nap(bench.loop, seconds(1)), bench.world);
  });
  CHECK(holds(when.broken_rule, not_asked));
  // Not even when no time has passed, and no loop was turned.
  const auto none = sim::search(
      3, [](sim::test_bench& bench) { bench.always([] { return true; }, "nobody asks"); });
  CHECK(holds(none.broken_rule, not_asked));
}

TEST_CASE("asked: so is one that turns it itself for a part of the way") {
  const auto before = sim::search(3, [](sim::test_bench& bench) {
    bench.always([] { return true; }, "for ever");
    exec::run(bench.loop, nap(bench.loop, seconds(1)), bench.world);
    bench.run(nothing());
  });
  CHECK(holds(before.broken_rule, not_asked));
  const auto after = sim::search(3, [](sim::test_bench& bench) {
    bench.always([] { return true; }, "for ever");
    bench.run_first(nothing());
    exec::run(bench.loop, nap(bench.loop, seconds(1)), bench.world);
  });
  CHECK(holds(after.broken_rule, not_asked));
  const auto late = sim::search(3, [](sim::test_bench& bench) {
    bench.run_first(nothing());
    bench.always([] { return true; }, "nobody asks");
  });
  CHECK(holds(late.broken_rule, not_asked));
}

TEST_CASE("asked: so is one whose own turns take no time, after a run_first()") {
  const auto found = sim::search(3, [](sim::test_bench& bench) {
    int n = 0;
    bench.always([&] { return n <= 1; }, "at most one");
    bench.run_first(nothing());
    // The clock stands still.
    exec::run(bench.loop, up_and_down(bench.loop, n), bench.world);
  });
  CHECK(holds(found.broken_rule, not_asked));
}

TEST_CASE("asked: a loop of the test's own is its own when no always() or when() is open") {
  CHECK(bool(sim::search(3, [](sim::test_bench& bench) {
    bench.when([] { return true; }, "at once", [] {});
    bench.run_first(nothing());
    exec::run(bench.loop, nap(bench.loop, seconds(1)), bench.world);
    bench.always([] { return true; }, "from here on"); // the clock has moved before it
    bench.run(nap(bench.loop, seconds(1)));
    exec::run(bench.loop, nap(bench.loop, seconds(1)), bench.world);
  })));
}

TEST_CASE("asked: a bench without a search says so too, when it goes") {
  const auto [aborted, text] = dies([] {
    sim::test_bench bench;
    bench.always([] { return false; }, "nobody asks");
    exec::run(bench.loop, nap(bench.loop, seconds(1)), bench.world);
  });
  CHECK(aborted);
  CHECK(holds(text, not_asked));
}

TEST_CASE("asked: after run() nothing can be asked for") {
  const auto rule_of = [](auto ask) {
    return sim::search(
               1,
               [](sim::test_bench& bench, const auto& asks) {
                 bench.run(nothing());
                 asks(bench);
               },
               ask)
        .broken_rule;
  };
  CHECK_EQ(rule_of([](sim::test_bench& b) { b.after(seconds(1), "rain", [] {}); }),
           "after() comes before run(), after which nothing happens: rain");
  CHECK_EQ(rule_of([](sim::test_bench& b) { b.when([] { return true; }, "rain", [] {}); }),
           "when() comes before run(), after which nobody asks: rain");
  CHECK_EQ(rule_of([](sim::test_bench& b) { b.always([] { return true; }, "dry"); }),
           "always() comes before run(), after which nobody asks: dry");
}

TEST_CASE("asked: what when() does may be what a further source waits for") {
  CHECK(bool(sim::search(3, [](sim::test_bench& bench) {
    slot in;
    bool pulled = false;
    bench.after(seconds(5), "the plug is pulled", [&] { pulled = true; });
    bench.when([&] { return pulled; }, "the card is put in", [&] { in.card = true; });
    bench.run(until_card(in), in);
  })));
}

// --- the seeds

TEST_CASE("asked: a search without a seed is the caller's mistake, and panics") {
  const auto [aborted, text] =
      dies([] { (void)sim::search(0, [](sim::test_bench& bench) { bench.must(false, "no"); }); });
  CHECK(aborted);
  CHECK(holds(text, "no seed to run"));
}

TEST_CASE("asked: a VTR_SEED that is no seed ends the program and is named") {
  for (const char* const seed : {"abc", "-1", "6abc", " 6", "+6", "18446744073709551616",
#ifndef _WIN32 // there it is not set then
                                 "",
#endif
                                 "0x6"}) {
    const auto [aborted, text] = dies([seed] {
      testing::limit_child(20);
      set_seed(seed);
      (void)sim::search(5, [](sim::test_bench& bench) { bench.must(false, "never"); });
    });
    CHECK(aborted);
    CHECK(holds(text, "VTR_SEED is \"" + std::string(seed) + "\", which is no seed"));
  }
}

TEST_CASE("asked: VTR_SEED takes the first number and the last, good or bad") {
  for (const char* const seed : {"0", "18446744073709551615"})
    for (const bool good : {true, false}) {
      const auto [aborted, text] = dies([seed, good] {
        testing::limit_child(20);
        set_seed(seed);
        const auto found = sim::search(
            5, [good](sim::test_bench& bench) { bench.must(good, "never by {}", bench.seed()); });
        std::fprintf(stderr, "%d runs, %s\n%s", static_cast<int>(found.runs),
                     found ? "good" : "bad", found.story.c_str());
        std::abort();
      });
      CHECK(aborted);
      CHECK(holds(text, good ? "1 runs, good\nseed " + std::string(seed) + " keeps every rule. "
                             : "1 runs, bad\nseed " + std::string(seed) + " breaks the rule"));
    }
}

// --- VTR_SEEDS

namespace {
// What a search of `own` seeds found, in a child with VTR_SEEDS=`range`, or its panic.
template <class Test>
std::string with_seeds(const char* range, Test test, std::uint64_t own = 5) {
  return dies([&] {
           testing::limit_child(20);
           set_seeds(range);
           const auto found = sim::search(own, test);
           std::fprintf(stderr, "%d runs, %d differ, %d messages, first %d by \"%s\"\n%s",
                        static_cast<int>(found.runs), static_cast<int>(found.different),
                        static_cast<int>(found.seen.messages), static_cast<int>(broken_seed(found)),
                        found.broken_rule.c_str(), found.story.c_str());
           std::abort();
         })
      .second;
}
} // namespace

TEST_CASE("asked: a VTR_SEEDS that is no range ends the program and is named") {
  for (const char* const range :
       {"7", "7-", "-7", "-", "9-7", "a-7", "7-b", "7-8-9", "7 - 9", "1-18446744073709551616"}) {
    const std::string text =
        with_seeds(range, [](sim::test_bench& bench) { bench.must(false, "never"); });
    CHECK(holds(text, "VTR_SEEDS is \"" + std::string(range) + "\", which is no range of seeds"));
  }
  const auto [aborted, text] = dies([] {
    testing::limit_child(20);
    set_seed("7");
    set_seeds("7-9");
    (void)sim::search(5, [](sim::test_bench& bench) { bench.must(false, "never"); });
  });
  CHECK(aborted);
  CHECK(holds(text, "VTR_SEED and VTR_SEEDS are both set"));
}

TEST_CASE("asked: with VTR_SEEDS a good range is run whole, and the report says which it was") {
  const std::string text = with_seeds("301-350", [](sim::test_bench& bench) {
    bench.note("{}", bench.seed());
    bench.must(bench.seed() >= 301 && bench.seed() <= 350, "in the range");
  });
  CHECK(holds(text, "50 runs, 50 differ, 0 messages, first 0 by \"\"\n"
                    "50 runs, no rule broken. 50 of them differ.\n"));
  CHECK(holds(text, "They were the seeds 301 to 350 (VTR_SEEDS), not the test's own, 1 to 5.\n"));
  CHECK(holds(with_seeds("301-302", [](sim::trial&) {}),
              "first 0 by \"a run asks for something\"\n2 runs, and none asked for anything"));
}

TEST_CASE("asked: with VTR_SEEDS each seed that breaks a rule is told, three of them whole") {
  const std::string text = with_seeds("11-50", [](sim::test_bench& bench) {
    club c(bench);
    c.run(1);
    bench.note("{}", bench.seed());
    bench.must(bench.seed() % 10 != 0, "never by {}", bench.seed());
  });
  CHECK(holds(text, "40 runs, 36 differ, 36 messages, first 20 by \"never by 20\"\n"));
  CHECK_EQ(count(text, "Ann -> Bob"), 3u);
  for (const char* const seed : {"20", "30", "40"})
    CHECK(holds(text, "\nAgain: VTR_SEED=" + std::string(seed) + "\n"));
  CHECK(holds(text, "\nAgain: VTR_SEED=40\nseed 50 breaks the rule \"never by 50\"\n"
                    "VTR_SEEDS=11-50: 40 runs, and 4 broke a rule: 20, 30, 40, 50\n"));
  CHECK(lacks(text, "It stopped there"));
  CHECK(lacks(text, "no rule broken"));
  // A good seed after the last bad one adds nothing to the text.
  const std::string one =
      with_seeds("1-9", [](sim::trial& trial) { trial.must(trial.seed() != 4, "never four"); });
  CHECK(holds(one, "9 runs, 1 differ, 0 messages, first 4 by \"never four\"\n"));
  CHECK(holds(one, "\nVTR_SEEDS=1-9: 9 runs, and 1 broke a rule: 4\n"));
  CHECK(lacks(one, "no rule broken"));
}

TEST_CASE("asked: with VTR_SEEDS it stops at 100 broken seeds, and names the rest") {
  const std::string text =
      with_seeds("1-1000", [](sim::trial& trial) { trial.must(trial.seed() < 7, "small"); });
  CHECK(holds(text, "106 runs, "));
  CHECK(holds(text, ": 106 runs, and 100 broke a rule: 7, 8, "));
  CHECK(holds(text, ", 106\nIt stopped there, for each of them keeps its memory until the program "
                    "ends. The seeds after it: VTR_SEEDS=107-1000\n"));
}

TEST_CASE("asked: with VTR_SEEDS it stops at a seed whose repeat does not end") {
  static std::mutex global;
  const std::string text = with_seeds("1-9", [](sim::test_bench& bench) {
    const std::lock_guard held(global);
    bench.must(bench.seed() != 2, "never two");
  });
  CHECK(holds(text, "Run once more, this seed does not end: "));
  CHECK(holds(text, "VTR_SEEDS=1-9: 2 runs, and 1 broke a rule: 2\nIt stopped there, for what does "
                    "not end may hold up the next one. The seeds after it: VTR_SEEDS=3-9\n"));
}

TEST_CASE("asked: with VTR_SEEDS the last number there is ends the range, and a panic names it") {
  const char* const range = "18446744073709551614-18446744073709551615";
  CHECK(holds(with_seeds(range, [](sim::trial& trial) { trial.must(true, "fine"); }),
              "2 runs, 1 differ, "));
  CHECK(holds(with_seeds(range, [](sim::trial& trial) { trial.must(false, "never"); }),
              ": 2 runs, and 2 broke a rule: 18446744073709551614, 18446744073709551615\n"));
  const auto panics_at = [](std::uint64_t seed) {
    return with_seeds("3-9", [seed](sim::trial& trial) { VTR_ASSERT(trial.seed() != seed); });
  };
  // This one first: on Windows a later child runs the case from its start, with no text for the
  // calls before its own, and the other check would then print the words that this one looks for.
  CHECK(lacks(panics_at(9), "the seeds after it"));
  CHECK(holds(panics_at(5), "in the run of seed 5: VTR_SEED=5\n"
                            "the seeds after it: VTR_SEEDS=6-9\n"));
}

// --- the same seed, another run

TEST_CASE("asked: a static that makes the same seed another run is told") {
  const auto grows = sim::search(100, [](sim::test_bench& bench) {
    static int runs = 0;
    ++runs;
    bench.must(runs < 7, "fewer than 7: {}", runs);
  });
  CHECK_EQ(broken_seed(grows), 7u);
  CHECK_EQ(grows.broken_rule, "fewer than 7: 7");
  CHECK(holds(grows.story, "\nRun once more, this seed has another story: something outlives a "));
  const auto once = sim::search(100, [](sim::test_bench& bench) {
    static bool first = true;
    bench.must(!std::exchange(first, false), "not the first");
  });
  CHECK(holds(once.story, "\nRun once more, this seed keeps every rule: something outlives a "));
}

TEST_CASE("asked: a seed that does the same again is run twice, and not told of") {
  int runs = 0;
  const auto found = sim::search(
      1000,
      [](sim::test_bench& bench, const auto& ran) {
        ++ran.get();
        lossy_talk(bench);
      },
      std::ref(runs));
  CHECK(!found);
  CHECK_EQ(static_cast<std::uint64_t>(runs), found.runs + 1);
  CHECK(lacks(found.story, "Run once more"));
}

TEST_CASE("asked: a repeat that waits for what the broken run holds is given up, and told") {
  static std::mutex global;
  const auto found = sim::search(3, [](sim::test_bench& bench) {
    const std::lock_guard held(global);
    bench.must(bench.seed() != 2, "never two");
  });
  CHECK_EQ(broken_seed(found), 2u);
  CHECK(holds(found.story, "\nRun once more, this seed does not end: something outlives a run "));
  CHECK(bool(sim::search(3, quiet_talk))); // the next one has nothing of it
}

// --- try_run

TEST_CASE("asked: run() ends a task that try_run() has left, by closing() or by waiting") {
  using end = sim::test_bench::end;
  CHECK(bool(sim::search(3, [](sim::test_bench& bench) {
    club c(bench);
    bench.must(bench.try_run(c.hear(), seconds(5)) != end::done, "nothing comes");
    bench.run(nothing()); // else the pool panics: a lease is out
  })));
  CHECK(bool(sim::search(3, [](sim::test_bench& bench) {
    bench.must(bench.try_run(nap(bench.loop, seconds(9)), seconds(5)) == end::late, "it is late");
    bench.run(nothing());
    bench.must(bench.world.now() == time::instant{} + seconds(9), "it was waited for");
  })));
  const auto never = sim::search(3, [](sim::test_bench& bench) {
    (void)bench.try_run(for_ever(bench.loop), seconds(1));
    bench.run(nothing());
  });
  CHECK(holds(never.broken_rule, "every started task ends when closing() is told; one has not "));
}

TEST_CASE("asked: a task that try_run() leaves behind is a rule, unless it has ended since") {
  using end = sim::test_bench::end;
  const auto left = sim::search(3, [](sim::test_bench& bench) {
    bench.must(bench.try_run(nap(bench.loop, seconds(9)), seconds(1)) == end::late, "it is late");
  });
  CHECK(holds(left.broken_rule, "a task that try_run() leaves has ended when the test does"));
  CHECK(bool(sim::search(3, [](sim::test_bench& bench) {
    bench.must(bench.try_run(nap(bench.loop, seconds(9)), seconds(1)) == end::late, "it is late");
    bench.run(nap(bench.loop, seconds(10)));
  })));
}

TEST_CASE("asked: when a pool goes before such a task, the panic says whose fault it is") {
  const auto [aborted, text] = dies([] {
    (void)sim::search(3, [](sim::test_bench& bench) {
      club c(bench);
      (void)bench.try_run(c.hear(), seconds(1));
    });
  });
  CHECK(aborted);
  CHECK(holds(text, "\nin the run of seed 1: VTR_SEED=1\ntry_run() left a task that has not "));
}

TEST_CASE("asked: a panic while the loop turns is not laid at a missing run()") {
  const auto [aborted, text] = dies([] {
    (void)sim::search(3, [](sim::test_bench& bench) {
      bench.run_first([](sim::test_bench& on) -> task<void> {
        on.start("beside", for_ever(on.loop));
        VTR_ASSERT(on.seed() == 0);
        co_return;
      }(bench));
    });
  });
  CHECK(aborted);
  CHECK(holds(text, "in the run of seed 1: "));
  CHECK(lacks(text, "still to come"));
}

// --- what is said of a search

TEST_CASE("asked: runs that differ in their times alone are not called the same") {
  const auto found = sim::search(100, [](sim::test_bench& bench) {
    bench.run(nap(bench.loop, milliseconds(static_cast<std::int64_t>(bench.dice().below(4)))));
  });
  CHECK_EQ(found.different, 4u);
  CHECK_EQ(found.story, "100 runs, no rule broken. 4 of them differ.\n");
  // Nor when they end together and something in between came sooner.
  const auto between = sim::search(100, [](sim::test_bench& bench) {
    const auto first = milliseconds(static_cast<std::int64_t>(1 + bench.dice().below(4)));
    bench.run_first(nap(bench.loop, first));
    bench.run(nap(bench.loop, seconds(1) - first));
  });
  CHECK_EQ(between.different, 4u);
}

TEST_CASE("asked: a report says what it compares, and when there is nothing to compare") {
  const auto same = sim::search(3, [](sim::test_bench& bench) { bench.run(nothing()); });
  CHECK_EQ(same.story, "3 runs, no rule broken. All of them were the same, by their messages, "
                       "notes and times.\n");
  const auto unknown = sim::search(3, [](sim::trial& trial) { trial.must(true, "fine"); });
  CHECK_EQ(unknown.story,
           "3 runs, no rule broken. No message and no note tells whether they differ.\n");
  const auto noted = sim::search(3, [](sim::trial& trial) {
    trial.note("{}", trial.seed());
    trial.must(true, "fine");
  });
  CHECK_EQ(noted.story, "3 runs, no rule broken. 3 of them differ.\n");
}

TEST_CASE("asked: a search in which no run asks for anything fails, and says so") {
  const auto trials = sim::search(3, [](sim::trial& trial) { trial.note("{}", trial.seed()); });
  CHECK(!trials);
  CHECK_EQ(broken_seed(trials), 0u);
  CHECK_EQ(trials.runs, 3u);
  CHECK_EQ(trials.broken_rule, "a run asks for something");
  CHECK(holds(trials.story, "3 runs, and none asked for anything: no must() was reached, "));
  // The bench's own calls are no question of the test's.
  const auto planned = sim::search(3, [](sim::test_bench& bench) {
    bench.after(seconds(1), "rain", [] {});
    (void)bench.socket("Ann");
  });
  CHECK_EQ(planned.broken_rule, "a run asks for something");
}

TEST_CASE("asked: one run of a search that asks is enough, by must() or by turning the loop") {
  CHECK(bool(sim::search(3, [](sim::trial& trial) {
    if (trial.seed() == 2)
      trial.must(true, "fine");
  })));
  CHECK(bool(sim::search(3, [](sim::test_bench& bench) { bench.run(nothing()); })));
  CHECK(bool(sim::search(3, [](sim::test_bench& bench) {
    exec::run(bench.loop, nap(bench.loop, seconds(1)), bench.world);
  })));
}

TEST_CASE("asked: watch() on a world in which nobody speaks is told, in good runs and bad") {
  const auto watching = [](std::uint64_t bad) {
    return sim::search(
               3,
               [](sim::trial& trial, std::uint64_t breaks) {
                 sim::world other(trial.seed());
                 trial.watch(other);
                 trial.must(trial.seed() != breaks, "never");
               },
               bad)
        .story;
  };
  CHECK(holds(watching(0), "\n0 messages: 0 lost, "));
  CHECK(holds(watching(2), "\nNo message was heard in the world that watch() names.\n"));
}

// --- the program's end

#ifndef _WIN32
TEST_CASE("asked: the story is out before a pool that the test case lent ends the program") {
  const auto [aborted, text] = dies([] {
    ::dup2(2, 1); // the report's stream
    paged_buffer_pool<> lent(100);
    (void)sim::search(
        3,
        [](sim::test_bench& bench, const auto& pool) {
          auto radio = bench.socket("Ann");
          bench.run([](sim::datagram_socket& at, paged_buffer_pool<>& paper) -> task<void> {
            (void)co_await at.receive_from(paper.try_acquire());
          }(radio, pool.get()));
        },
        std::ref(lent));
  });
  CHECK(aborted);
  const std::size_t story = text.find("seed 1 breaks the rule"), leak = text.find("live_bytes");
  CHECK(story < leak && leak != std::string::npos);
}
#endif

#ifndef _WIN32
namespace {
volatile std::sig_atomic_t code_told = 0;
void takes_three(int, siginfo_t* about, void*) { code_told = about->si_signo == SIGABRT ? 7 : 8; }
} // namespace
TEST_CASE("asked: a handler of SIGABRT that takes three arguments is back after a search") {
  struct sigaction three{}, before{}, now{};
  three.sa_sigaction = takes_three;
  three.sa_flags = SA_SIGINFO;
  REQUIRE(::sigaction(SIGABRT, &three, &before) == 0);
  (void)sim::search(1, quiet_talk);
  ::sigaction(SIGABRT, &before, &now);
  CHECK((now.sa_flags & SA_SIGINFO) != 0);
  CHECK(now.sa_sigaction == takes_three);
  // And is called as before.
  ::sigaction(SIGABRT, &now, nullptr);
  ::raise(SIGABRT);
  ::sigaction(SIGABRT, &before, nullptr);
  CHECK_EQ(static_cast<int>(code_told), 7);
}
#endif

TEST_CASE("asked: a check that fails in a child process of a run is that child's") {
  std::string texts;
  CHECK(bool(sim::search(
      3,
      [](sim::test_bench& bench, const auto& said) {
        bench.must(true, "asked");
        // The first goes on after it, the second and the third end there; no rule broke.
        const auto check = dies([] {
          testing::limit_child(20);
          CHECK(1 == 2);
          std::fputs("goes on\n", stderr);
        });
        const auto require = dies([] {
          testing::limit_child(20);
          REQUIRE(1 == 3);
          std::abort();
        });
        const auto skip = dies([] {
          testing::limit_child(20);
          SKIP("not here");
        });
        CHECK(!check.first);
        CHECK(!require.first);
        CHECK(!skip.first);
        said.get() += check.second + require.second + skip.second;
      },
      std::ref(texts))));
  CHECK_EQ(count(texts, "check failed: 1 == 2\ngoes on\n"), 3u);
  CHECK_EQ(count(texts, "check failed: 1 == 3\n"), 3u);
  CHECK_EQ(count(texts, "skipped: not here\n"), 3u);
  CHECK(lacks(texts, "FAILED")); // no child went on as if it were the test program
}

TEST_CASE("asked: a rule that breaks in a child process of a run ends the child, with its story") {
  std::string texts;
  CHECK(bool(sim::search(
      3,
      [](sim::test_bench& bench, const auto& said) {
        bench.must(true, "asked");
        const auto [aborted, text] = dies([&] {
          testing::limit_child(20);
          bench.must(bench.seed() == 0, "never here");
        });
        CHECK(aborted);
        said.get() += text;
      },
      std::ref(texts))));
  CHECK_EQ(count(texts, " breaks the rule \"never here\""), 3u);
}
