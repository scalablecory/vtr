// A board that counts how often each core's loop went round, and how often it slept, for what the
// shop as a machine tells of itself (models.hpp, core_work). In the place of the board:
//
//   shop::counted_board<net::watched_board<my_board>> board;
//   ... board.rounds()[core] ...     // on that core
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/net_config/every_core.hpp>
#include <vtr/time/time.hpp>

namespace shop {

using namespace vtr;

// Of one core, which alone writes and reads it: no other core's line is touched for it.
struct alignas(64) core_rounds {
  std::uint64_t passes = 0, sleeps = 0;
};

template <net::many_core_board Board>
class counted_board : public Board {
public:
  using Board::Board;

  // What another core has below its network.
  class core_type : public Board::core_type {
  public:
    core_type(counted_board& on, std::size_t core)
        : Board::core_type(on, core), mine_(&on.rounds_[core]) {}
    bool poll() noexcept {
      ++mine_->passes;
      return Board::core_type::poll();
    }
    void wait(time::instant deadline) noexcept {
      ++mine_->sleeps;
      Board::core_type::wait(deadline);
    }

  private:
    core_rounds* mine_;
  };
  bool poll() noexcept { // core 0's, and the next one too
    ++rounds_[0].passes;
    return Board::poll();
  }
  void wait(time::instant deadline) noexcept {
    ++rounds_[0].sleeps;
    Board::wait(deadline);
  }

  // By the cores' numbers. They live as long as the board.
  [[nodiscard]] std::span<const core_rounds> rounds() const noexcept { return rounds_; }

private:
  std::array<core_rounds, 64> rounds_; // net::run_on_every_core has no more cores
};

} // namespace shop
