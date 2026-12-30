// A board that knows how much each of its cores computes; vtr/exec/core_use.hpp says what counts:
//
//   net::watched_board<my_board> board;              // in the place of my_board
//   net::run_on_every_core(board, config, program);  // or net::machine
//   ...
//   const exec::core_use one = board.use_of(1);      // from any core, busy and elapsed
//
// It reads the clock twice for each sleep. A program without it has nothing of that.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <span>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/exec/core_use.hpp>
#include <vtr/net_config/detail/crew.hpp>
#include <vtr/net_config/every_core.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

// A board for one core. It has no atomics.
template <board Board>
class watched_board : public Board {
public:
  // From what the board is made from.
  template <class... Args>
    requires std::constructible_from<Board, Args...>
  explicit watched_board(Args&&... args) : Board(std::forward<Args>(args)...) {
    watch_.wakes(this->loop().now());
  }
  void wait(time::instant deadline) noexcept {
    watch_.around(this->loop(), [&] { Board::wait(deadline); });
  }

  // What the core did until now. It is number 0; panics for another.
  [[nodiscard]] exec::core_use use_of(std::size_t core) noexcept {
    VTR_ASSERT(core == 0);
    return watch_.at(this->loop().now());
  }

private:
  exec::core_watch watch_;
};

// A board for several, on processors that write 64 bits at once.
template <many_core_board Board>
class watched_board<Board> : public Board {
public:
  // As above, on core 0.
  template <class... Args>
    requires std::constructible_from<Board, Args...>
  explicit watched_board(Args&&... args) : Board(std::forward<Args>(args)...) {
    watches_[0].wakes(this->loop().now());
  }

  // What another core has below its network. While it is there, the core counts as awake or asleep;
  // else as asleep.
  class core_type : public Board::core_type {
  public:
    core_type(watched_board& on, std::size_t core)
        : Board::core_type(on, core), watch_(&on.watches_[core]) {
      watch_->wakes(this->loop().now());
    }
    ~core_type() { watch_->sleeps(this->loop().now()); }
    core_type(const core_type&) = delete;
    core_type& operator=(const core_type&) = delete;
    void wait(time::instant deadline) noexcept {
      watch_->around(this->loop(), [&] { Board::core_type::wait(deadline); });
    }

  private:
    exec::shared_core_watch* watch_;
  };
  void wait(time::instant deadline) noexcept { // core 0's
    watches_[0].around(this->loop(), [&] { Board::wait(deadline); });
  }

  // One for each of cores(), by their numbers, for any core to ask at() with the time of its own
  // loop. They live as long as the board.
  [[nodiscard]] std::span<const exec::shared_core_watch> watches() const noexcept {
    return std::span(watches_).first(static_cast<const Board&>(*this).cores());
  }
  // What a core did until now, by core 0's loop: for core 0. Panics for one that is not there.
  [[nodiscard]] exec::core_use use_of(std::size_t core) noexcept {
    VTR_ASSERT(core < watches().size());
    return watches_[core].at(this->loop().now());
  }

private:
  std::array<exec::shared_core_watch, detail::crew_most> watches_;
};

} // namespace vtr::net
