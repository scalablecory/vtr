// net::testing::office_cores: a computer in the office (office.hpp) with several cores, so that a
// program for net::run_on_every_core (vtr/net_config/every_core.hpp) is tested as it is:
//
//   net::testing::office office;
//   net::testing::office_cores board(office, 4);
//   net::run_on_every_core(board, {.hostname = "shop"},
//                          [](auto& net) { return serve(net); });   // takes no time
//
// Each core is a thread, and one of them runs at a time: whether the next one runs is drawn from
// the seed at each look at a core's events, so a run is the same each time, and another seed has
// the cores in another order. The office's clock goes on when all of them sleep. It is no test of
// what two cores do in the same nanosecond.
//
// Not for images.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vtr/exec/executor.hpp>
#include <vtr/net_config/every_core.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_board.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

// See the top of this file. `at` outlives it. Its calls are those of net::many_core_board.
class office_cores : public office_board {
public:
  // `there` cores, of which start_cores finds `answering` (all, without): a real one may not.
  explicit office_cores(office& at, std::size_t there, std::uint64_t seed = 1,
                        std::optional<std::size_t> answering = std::nullopt);
  ~office_cores();

  // What another core has below its network.
  class core_type {
  public:
    core_type(office_cores& on, std::size_t core)
        : on_(&on), core_(core), loop_(time::clock_ref(on.loop())), chance_(1000 + core) {}
    [[nodiscard]] exec::executor& loop() noexcept { return loop_; }
    [[nodiscard]] random::seeded_source& entropy() noexcept { return chance_; }
    bool poll() noexcept {
      on_->let_others_run(core_);
      return false;
    }
    void wait(time::instant deadline) noexcept { on_->sleep(core_, deadline); }

  private:
    office_cores* on_;
    std::size_t core_;
    exec::executor loop_;
    random::seeded_source chance_;
  };

  bool poll() noexcept {
    let_others_run(0);
    return office_board::poll();
  }
  void wait(time::instant deadline) noexcept { sleep(0, deadline); }

  [[nodiscard]] std::size_t cores() const noexcept { return there_; }
  std::size_t start_cores(std::size_t most) noexcept;
  void begin(std::size_t core, core_part part, void* with) noexcept;
  void rest() noexcept;
  void ring(std::size_t core) noexcept;

private:
  struct seats; // who runs, who sleeps and until when, and the threads

  void work(std::size_t core) noexcept; // a thread's
  void let_others_run(std::size_t core) noexcept;
  void sleep(std::size_t core, time::instant until) noexcept;

  office* office_;
  random::generator order_;
  std::size_t there_, answering_;
  seats* seats_; // its own
};
static_assert(many_core_board<office_cores>);

} // namespace vtr::net::testing
