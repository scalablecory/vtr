// Runs a test once for each seed until a rule breaks, and tells the story of that run:
//
//   void evening(sim::test_bench& bench) { ...; bench.must(pizzas <= 1, "never two pizzas"); }
//   TEST_CASE("one order gives one pizza") { CHECK(sim::search(1000, evening)); }
//
// The test takes a `test_bench&`, or a `trial&` when it brings a world of its own. What else
// `search` is given goes to every run as a constant copy, so that no run changes another;
// std::ref gives them something to share.
//
// In a run a CHECK or a REQUIRE is a rule too, and the first that fails ends the run.
//
// VTR_SEED=6 in the environment runs seed 6 alone and prints its whole story.
//
// What stays behind. A task that waits holds references into the frames around it, so a run
// whose rule broke, or whose task never ends, can be neither unwound nor destroyed. Such a run
// stays as it is until the program ends, on a thread of its own that sleeps, with its memory.
// A search stops there, so that is one run at most. A search that finds nothing leaves
// nothing. The runs of a search follow each other on that one thread, never two at a time.
//
// A panic, an uncaught exception and any other abort() in a run end the program, as
// elsewhere; the last line of the output then has the seed.
#pragma once

#include <concepts>
#include <cstdint>
#include <functional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/sim/test_bench.hpp>
#include <vtr/sim/trial.hpp>

namespace vtr::sim {

// What a search found: true when no rule broke.
struct [[nodiscard]] found {
  std::uint64_t broken_seed = 0; // the first seed that breaks a rule, or 0
  std::string broken_rule{};     // that rule, with its values
  std::string story{};           // what was printed of that run
  std::uint64_t runs = 0;        // that were made
  std::uint64_t different = 0;   // among them, by their messages and events
  weather_seen seen{};           // in all runs together
  explicit operator bool() const noexcept { return broken_seed == 0; }
};

namespace detail {
// A search at work, for the runs that it makes.
class searching {
public:
  virtual ~searching() = default;
  virtual void begin(trial& t) noexcept = 0;
  // The test has returned.
  virtual void end(trial& t) = 0;
  virtual void end(test_bench& t) = 0;

protected:
  // What a search may do with a trial.
  static void belongs_to(trial& t, searching* s) noexcept { t.search_ = s; }
  static void keep_whole_story(trial& t) noexcept { t.keep_whole_story(); }
  static std::string told(const trial& t, const std::string& rule, bool whole) {
    return t.told(rule, whole);
  }
  static std::uint64_t kind(const trial& t) noexcept { return t.kind_; }
  static const weather_seen& seen(const trial& t) noexcept { return t.seen_; }
  static const auto& planned(const trial& t) noexcept { return t.planned_; }
  static bool over(const test_bench& b) noexcept { return b.over_ || b.no_task_left(); }
  [[noreturn]] static void break_rule(trial& t, std::string rule) { t.broken(std::move(rule)); }

private:
  friend class sim::trial;
  // A rule of `t` broke: does not return.
  [[noreturn]] virtual void broken(trial& t, std::string rule) = 0;
};
// Says that tasks of the run are alive while no loop turns them: a panic then comes from a
// test that did not call run(), and its text says so.
void tasks_left(bool some) noexcept;

using run_function = std::function<void(std::uint64_t seed, searching&)>;
found search(std::uint64_t seeds, run_function run);
} // namespace detail

// Runs `test` with the seeds 1 to `seeds`, up to the first that breaks a rule, and prints
// what it found. One search at a time, and none within another's run.
template <class Test, class... Args>
  requires(std::invocable<const Test&, test_bench&, const Args&...> ||
           std::invocable<const Test&, trial&, const Args&...>)
found search(std::uint64_t seeds, Test test, Args... args) {
  using bench = std::conditional_t<std::invocable<const Test&, test_bench&, const Args&...>,
                                   test_bench, trial>;
  return detail::search(seeds, [test = std::move(test), args = std::tuple(std::move(args)...)](
                                   std::uint64_t seed, detail::searching& s) {
    bench b(seed);
    s.begin(b);
    std::apply([&](const auto&... each) { test(b, each...); }, args);
    s.end(b);
  });
}

} // namespace vtr::sim
