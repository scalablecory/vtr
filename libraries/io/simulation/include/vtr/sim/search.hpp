// Runs a test once for each seed until a rule breaks, and tells the story of that run:
//
//   void evening(sim::test_bench& bench) { ...; bench.must(pizzas <= 1, "never two pizzas"); }
//   TEST_CASE("one order gives one pizza") { CHECK(sim::search(1000, evening)); }
//
// The test takes a `test_bench&`, or a `trial&` when it brings a world of its own. What else
// `search` is given goes to every run as a constant copy, so that no run changes another;
// std::ref gives them something to share.
//
// In a run a CHECK or a REQUIRE is a rule too, and the first that fails ends the run. One that
// holds is not seen here, so a test has a must() or turns the bench's loop: a search in which
// no run did either has asked for nothing, and fails.
//
// VTR_SEED=6 in the environment runs seed 6 alone and prints its whole story; the program
// ends when it holds anything but a seed. VTR_SEEDS=301-30000 runs those seeds instead of the
// test's own, and goes on after one that breaks a rule: it tells the first three stories, one
// line for each further seed, and at the end the list of them. It stops at 100, for each keeps
// its thread and its memory, and where a repeat does not end. A panic still ends the program,
// and names the seeds that are left. `found` then has the first broken seed and counts all runs.
//
// A seed that breaks a rule is run once more, to see that it does the same again. When it
// does not, something outlives a run, and the report says so: a static in the test, a global,
// what std::ref shares. VTR_SEED then may show another run than the one that was found. The
// second run gets 3 s of real time and 20 times what the first took: it may wait for a lock
// that the first holds.
//
// What stays behind. A task that waits holds references into the frames around it, so a run
// whose rule broke, or whose task never ends, can be neither unwound nor destroyed. Such a run
// stays as it is until the program ends, on a thread of its own that sleeps, with its memory.
// A search stops there, so those are that run and the one that repeats it. What they use has
// to stay as well: a pool is made in the test's function, not outside and lent to it, and not
// as a static. A search that finds nothing leaves nothing. The runs of a search follow each
// other, never two at a time.
//
// A panic, an uncaught exception and any other abort() in a run end the program, as
// elsewhere; the last line of the output then has the seed. A handler of SIGABRT that was
// there before the search is not called for them (AddressSanitizer's with handle_abort=1 is
// one); it is back, as it was, when the search ends.
#pragma once

#include <concepts>
#include <cstdint>
#include <functional>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/sim/test_bench.hpp>
#include <vtr/sim/trial.hpp>

namespace vtr::sim {

// What a search found: true when rules were asked and none broke.
struct [[nodiscard]] found {
  // The first seed that breaks a rule; none also when the search fails for having asked nothing.
  std::optional<std::uint64_t> broken_seed{};
  std::string broken_rule{};   // that rule, with its values
  std::string story{};         // what was printed: that run's, or what a good search says
  std::uint64_t runs = 0;      // that were made, without the one that repeats a broken one
  std::uint64_t different = 0; // among them, by their messages, notes and times
  weather_seen seen{};         // in all runs together
  explicit operator bool() const noexcept { return !broken_seed && broken_rule.empty(); }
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
  static bool watch_asked(const trial& t) noexcept { return t.watch_asked_; }
  static void must_have_run(test_bench& b) { b.must_have_run(); }
  static bool asked(const trial& t) noexcept { return t.asked_; }
  static bool turned(const test_bench& b) noexcept { return b.turns_ != 0; }
  [[noreturn]] static void break_rule(trial& t, std::string rule) { t.broken(std::move(rule)); }

private:
  friend class sim::trial;
  // A rule of `t` broke: does not return.
  [[noreturn]] virtual void broken(trial& t, std::string rule) = 0;
};
// What a panic of this run says from now on after the seed, of how the test came to it, with
// a newline at its end; null for nothing.
void add_to_panics(const char* text) noexcept;

using run_function = std::function<void(std::uint64_t seed, searching&)>;
found search(std::uint64_t seeds, run_function run);
} // namespace detail

// Runs `test` with the seeds 1 to `seeds`, up to the first that breaks a rule, and prints
// what it found. One search at a time, and none within another's run; without a seed it would
// say nothing, so that panics.
template <class Test, class... Args>
  requires(std::invocable<const Test&, test_bench&, const Args&...> ||
           std::invocable<const Test&, trial&, const Args&...>)
found search(std::uint64_t seeds, Test test, Args... args) {
  using bench = std::conditional_t<std::invocable<const Test&, test_bench&, const Args&...>,
                                   test_bench, trial>;
  static_assert(std::is_void_v<std::invoke_result_t<const Test&, bench&, const Args&...>>,
                "the test of a search returns void, and what must be true in it is for must(): "
                "nobody reads what it returns, and as a coroutine it would never run (bench.run() "
                "takes one)");
  return detail::search(seeds, [test = std::move(test), args = std::tuple(std::move(args)...)](
                                   std::uint64_t seed, detail::searching& s) {
    bench b(seed);
    s.begin(b);
    std::apply([&](const auto&... each) { test(b, each...); }, args);
    s.end(b);
  });
}

} // namespace vtr::sim
