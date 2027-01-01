// A world with what a test needs in it: a clock, devices, a network and an executor, and one
// loop that turns them all. `search` (search.hpp) gives one to each run; a test that wants
// one run makes its own.
//
// Three rules hold unasked in run and run_first: the task ends, it does not wait for what
// can never come, and it does not go round while the clock stands still.
#pragma once

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/trial.hpp>
#include <vtr/sim/world.hpp>

namespace vtr::sim {

namespace detail {
// What after() and when() do: anything that is called with nothing and returns nothing.
struct action {
  std::function<void()> run;
  template <class Act>
    requires std::invocable<Act&>
  action(Act act) : run(std::move(act)) {
    static_assert(std::is_void_v<std::invoke_result_t<Act&>>,
                  "what after() and when() do returns void; a coroutine here would never run: "
                  "have it start() one");
  }
};
} // namespace detail

// A trial with a world of its own, and the loop that turns it.
class test_bench : public trial {
public:
  explicit test_bench(std::uint64_t seed = 1) : trial(seed), world(seed) { watch_own(world); }
  ~test_bench() override;

  sim::world world;
  sim::virtual_clock clock{world};
  sim::io_backend devices{world};
  exec::executor loop{vtr::time::clock_ref(clock)};

  // The network of socket(). Its config() may be changed at any time.
  datagram_network& network();
  // A socket on the network's next machine: 10.0.0.1, 10.0.0.2 and so on, up to 254.
  datagram_socket socket(std::string_view who, std::uint16_t port = 7000);
  // Weather that the seed chooses: 1 to 200 ms on the way and up to 2 s of delay, 40% lost
  // and 30% doubled at most. Each of the last three is absent in half of the runs.
  [[nodiscard]] datagram_config any_weather() noexcept;

  // Does `act` once that time of the world has passed, or as soon as `is_time()` holds, which
  // is asked after each turn of the loop. `what` is its line in the story, and a good search
  // says in how many runs it came. What `act` uses must live until run() returns.
  void after(vtr::time::duration time, std::string_view what, detail::action act);
  void when(std::function<bool()> is_time, std::string_view what, detail::action act);
  // must(holds(), rule) after each turn of the loop, and at the end of run().
  //
  // It is run(), run_first() and try_run() that turn the loop and ask: a test that has a
  // when() or an always() and turns the loop itself, with exec::run say, breaks a rule. (One
  // whose task never waits turns no loop, and is not seen.)
  void always(std::function<bool()> holds, std::string_view rule);

  // Told by run(), when its task has ended: what start() has started stops then.
  [[nodiscard]] io::cancel_token closing() noexcept { return closing_.token(); }
  // Starts a task that runs beside the others, as `who`, which must outlive it.
  void start(const char* who, task<void> work);

  // Runs `work` to its end, and then the whole run: what is on its way arrives (for 60 s at
  // most), closing() is told, and every task that start() has started ends. `sources` are
  // further things that the loop polls, such as a simulated bus. Once in a run.
  template <class... Sources>
  void run(task<void> work, Sources&... sources) {
    run_first(std::move(work), sources...);
    finish_run(sources...);
  }
  // Runs `work` to its end while everything else goes on: for the parts before run().
  template <class... Sources>
  void run_first(task<void> work, Sources&... sources) {
    must_be_done(try_run(std::move(work), limit, sources...));
  }

  // How a task came out: it ended; or it waits, and nothing can happen any more; or it goes
  // round while the clock stands; or it has not ended within its limit.
  enum class end : std::uint8_t { done, stuck, spinning, late };
  // For a task that may never end: says how it came out. One that has not ended waits, and
  // goes on when the loop is turned again; run() ends it as it does those of start(), so it
  // takes closing(), or ends by itself. In a search that ends without run() a rule is broken
  // then: what the task uses would be destroyed below it.
  template <class... Sources>
  [[nodiscard]] end try_run(task<void> work, vtr::time::duration within, Sources&... sources);

  // The world's time that run and run_first give a task.
  vtr::time::duration limit = vtr::time::hours(24);

private:
  friend class detail::searching;
  // A test's fixture inherits from this class, and a name here, though private, hides its own
  // functions of that name: so none is a word that a fixture is likely to use.
  //
  // What tells that a task has ended.
  struct task_end : detached_hook {
    bool done = false;
  };
  task_end* begin_task(task<void> t);
  void finish_task(task_end* hook);
  bool task_waits() noexcept;    // one that try_run() has left
  void tell_panics() noexcept;   // what the text of a panic from now on adds
  bool after_turn();             // true: something of when() was done
  void asks_from_now() noexcept; // when() or always() has one more
  [[nodiscard]] bool somebody_asks() const noexcept;
  void must_have_looked(bool at_the_end = true);
  void must_be_done(end how);
  void must_have_run(); // for the search, when the test has returned
  void tell_closing();
  [[nodiscard]] bool all_arrived() const noexcept {
    return world.pending_events() <= ahead_ && !loop.has_ready();
  }
  [[nodiscard]] bool no_task_left() const noexcept { return loop.stats().live_tasks == 0; }
  // Turns the loop until `done()`.
  template <class Done, class... Sources>
  end turn_until(Done done, vtr::time::duration within, Sources&... sources);
  template <class... Sources>
  void finish_run(Sources&... sources) {
    turning_ = true;
    tell_panics();
    (void)turn_until([this] { return all_arrived(); }, vtr::time::seconds(60), sources...);
    tell_closing();
    must_be_done(turn_until([this] { return no_task_left() && !task_waits(); }, limit, sources...));
    over_ = true;
    turning_ = false;
    tell_panics();
  }

  struct occasion {
    std::function<bool()> is_time;
    std::string what;
    std::function<void()> act;
  };
  struct standing {
    std::function<bool()> holds;
    std::string rule;
  };
  std::optional<datagram_network> network_; // made by its first use
  unsigned machines_ = 0;                   // that have a socket
  io::cancel_source closing_;
  bool over_ = false;       // run() has returned
  std::size_t ahead_ = 0;   // events of after() that have not come
  std::uint64_t turns_ = 0; // of the loop so far
  std::vector<occasion> awaited_;
  std::vector<standing> always_;
  bool looked_ = false;            // after_turn() has run since the latest when() or always()
  vtr::time::instant looked_at_{}; // when it did; or when the first of them came
  std::uint64_t looked_after_ = 0; // resumptions of the loop's tasks, at that moment
  bool turning_ = false;           // the loop is being turned
  std::vector<task_end*> left_;    // of the tasks that try_run() has left
};

template <class... Sources>
test_bench::end test_bench::try_run(task<void> work, vtr::time::duration within,
                                    Sources&... sources) {
  task_end* const hook = begin_task(std::move(work));
  const end how = turn_until([hook] { return hook->done; }, within, sources...);
  finish_task(hook);
  return how;
}

template <class Done, class... Sources>
test_bench::end test_bench::turn_until(Done done, vtr::time::duration within, Sources&... sources) {
  constexpr std::uint32_t turns_without_time = 1'000'000;
  const vtr::time::instant last = world.now() + within;
  vtr::time::instant moved = world.now();
  for (std::uint32_t turns = 0;; ++turns) {
    // The last thing that happened is looked at too, and may make when() do something.
    if (done() && (!after_turn() || done()))
      return end::done;
    if (world.now() != moved) {
      moved = world.now();
      turns = 0;
    }
    if (turns > turns_without_time)
      return end::spinning;
    [[maybe_unused]] const auto advance = [this](auto& source) {
      if constexpr (exec::simulated_source<decltype(source)>)
        source.advance_to(world.now());
    };
    (advance(sources), ...);
    // What follows is as in exec::event_loop (change both).
    loop.fire_timers();
    loop.run_ready(exec::loop_config{}.ready_budget);
    bool progress = world.poll();
    ((progress |= sources.poll()), ...);
    progress |= after_turn(); // which may have given a source something
    if (progress || loop.has_ready() || done())
      continue;
    vtr::time::instant next = std::min(loop.next_timer(), world.next_event());
    [[maybe_unused]] const auto sooner = [&next](auto& source) {
      exec::min_deadline(next, source);
      if constexpr (exec::simulated_source<decltype(source)>)
        next = std::min(next, source.next_due());
    };
    (sooner(sources), ...);
    if (next == vtr::time::instant::max())
      return end::stuck;
    if (next > last)
      return end::late;
    world.wait(next);
    fold(static_cast<std::uint64_t>(world.now().ns)); // a run with other moments is another
  }
}

} // namespace vtr::sim
