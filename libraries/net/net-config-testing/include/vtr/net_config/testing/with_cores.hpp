// net::testing::with_cores<Board>: a simulated board (office_board.hpp, or one of a hypervisor)
// whose computer has several cores, for net::run_on_every_core (vtr/net_config/every_core.hpp).
//
// Each core is a thread, and one of them runs at a time: whether the next one runs is drawn from
// the seed at each look at a core's events, so a run is the same each time, and another seed has
// the cores in another order. The board's clock goes on when all of them sleep. It is no test of
// what two cores do in the same nanosecond.
//
// Not for images.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/exec/executor.hpp>
#include <vtr/net_config/every_core.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

// How many cores a computer has, and which order they run in.
struct cores_there {
  std::size_t count = 4;
  std::uint64_t seed = 1;
  std::optional<std::size_t> answering = std::nullopt; // of them; all, without
};

namespace detail {
// Whose turn it is. Its calls are of the core that has it, on whose time `now` is.
class core_turns {
public:
  core_turns(const cores_there& how, time::clock_ref clock);
  ~core_turns(); // when all have rested
  core_turns(const core_turns&) = delete;
  core_turns& operator=(const core_turns&) = delete;

  [[nodiscard]] std::size_t cores() const noexcept { return there_; }
  std::size_t start(std::size_t most) noexcept;
  void begin(std::size_t core, core_part part, void* with) noexcept;
  void rest() noexcept;
  void ring(std::size_t core) noexcept;
  void let_others_run(std::size_t core) noexcept;
  // Returns when the core is rung or `until` has come. On core 0 also when nobody has anything to
  // do: it lets the board's time go by until the time that it gets, and calls awake() then.
  std::optional<time::instant> sleep(std::size_t core, time::instant until) noexcept;
  void awake(std::size_t core) noexcept;

private:
  struct seats; // who runs, who sleeps and until when, and the threads

  void work(std::size_t core) noexcept; // a thread's

  time::clock_ref clock_;
  random::generator order_;
  std::size_t there_, answering_;
  seats* seats_; // its own
};

// What each core has of its own of a board's devices: nothing, or the board's `core_part`.
struct no_part {
  no_part(auto& /*board*/, std::size_t /*core*/, exec::executor& /*loop*/) noexcept {}
  static bool poll() noexcept { return false; }
};
template <class Board>
struct part_type_of {
  using type = no_part;
};
template <class Board>
  requires requires { typename Board::core_part; }
struct part_type_of<Board> {
  using type = typename Board::core_part;
};
template <class Board>
using part_of = typename part_type_of<Board>::type;
} // namespace detail

// See the top of this file. Its calls are those of net::many_core_board, and those of `Board`.
// A board whose cores have more than a loop each names a type `core_part`: made on its core of this
// board, the core's number and its loop, with a poll() that the loop makes. One with a
// before_sleep() is asked before each sleep of the core, which goes on at once when it says no.
template <class Board>
class with_cores : public Board {
public:
  // `rest`: what a `Board` is made from.
  template <class... Args>
  explicit with_cores(const cores_there& how, Args&&... rest)
      : Board(std::forward<Args>(rest)...), turns_(how, time::clock_ref(this->loop())) {}

  // What another core has below its network.
  class core_type {
  public:
    core_type(with_cores& on, std::size_t core)
        : on_(&on), core_(core), loop_(time::clock_ref(on.loop())), chance_(1000 + core),
          part_(on, core, loop_) {}
    [[nodiscard]] exec::executor& loop() noexcept { return loop_; }
    [[nodiscard]] random::seeded_source& entropy() noexcept { return chance_; }
    bool poll() noexcept {
      on_->turns_.let_others_run(core_);
      return part_.poll();
    }
    void wait(time::instant deadline) noexcept {
      if constexpr (requires { part_.before_sleep(); })
        if (!part_.before_sleep())
          return;
      (void)on_->turns_.sleep(core_, deadline);
    }
    // The core's queue of the card, on a board that has one for each (detail::spreading_board).
    [[nodiscard]] auto& lane() noexcept
      requires requires(detail::part_of<Board>& part) { part.lane(); }
    {
      return part_.lane();
    }
    void join() noexcept
      requires requires(detail::part_of<Board>& part) { part.join(); }
    {
      part_.join();
    }

  private:
    with_cores* on_;
    std::size_t core_;
    exec::executor loop_;
    random::seeded_source chance_;
    [[no_unique_address]] detail::part_of<Board> part_;
  };

  bool poll() noexcept {
    turns_.let_others_run(0);
    return Board::poll();
  }
  void wait(time::instant deadline) noexcept {
    if (const auto until = turns_.sleep(0, deadline)) {
      Board::wait(*until); // its events may ring
      turns_.awake(0);
    }
  }

  [[nodiscard]] std::size_t cores() const noexcept { return turns_.cores(); }
  std::size_t start_cores(std::size_t most) noexcept { return turns_.start(most); }
  void begin(std::size_t core, core_part part, void* with) noexcept {
    turns_.begin(core, part, with);
  }
  void rest() noexcept { turns_.rest(); }
  void ring(std::size_t core) noexcept { turns_.ring(core); }

  // Called by the program of `core`, which is not 0: it computes for so long. Its loop does not
  // turn, while the other cores and the time go on.
  void compute(std::size_t core, time::duration how_long) noexcept {
    const time::instant until = this->loop().now() + how_long;
    while (this->loop().now() < until)
      (void)turns_.sleep(core, until); // a ring is not heard before its loop turns
    turns_.ring(core);
  }

private:
  detail::core_turns turns_;
};

} // namespace vtr::net::testing
