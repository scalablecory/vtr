// platform::multicore: a board whose machine has other processor cores too, for a program on every
// core (net::run_on_every_core, whose net::many_core_board this is):
//
//   static platform::multicore<pc_board<e1000::e1000e_chip, platform::mmio_again>> board;
//   net::run_on_every_core(board, {.hostname = "shop"}, program);
//
// The board itself is core 0's, as without this. The other cores start once in a program's life and
// sleep between two calls. A header of its own: only an image that includes it compiles any of it.
// Mirrored in platforms/aarch64-uefi/include/vtr/platform/multicore_board.hpp: change both.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/time/time.hpp>

namespace vtr::platform {

// The other cores, of which a program has one set: who runs what.
class core_crew {
public:
  // The interrupt line that wakes a core here. The last one: a board counts its own from 0.
  static constexpr unsigned bell_line = msi_lines - 1;
  using part_type = void (*)(void* with, std::size_t core) noexcept;

  // How many cores run, core 0 included, and at most `most`. The first call starts that many.
  static std::size_t start(std::size_t most) noexcept {
    if (running == 0)
      running =
          start_cores(static_cast<unsigned>(std::clamp<std::size_t>(most, 1, max_cores)), &work);
    return std::min<std::size_t>(most, running);
  }
  // `core`, which has nothing to do, calls part(with, core).
  static void begin(std::size_t core, part_type part, void* with) noexcept {
    seat& its = seats[core];
    its.with = with;
    its.part.store(part, std::memory_order_release); // `with` is there
    ring(core);
  }
  static void ring(std::size_t core) noexcept {
    (void)interrupt_core(static_cast<unsigned>(core), bell_line);
  }
  // Whether a part has not returned yet.
  [[nodiscard]] static bool busy() noexcept {
    return std::ranges::any_of(seats, [](const seat& each) {
      return each.part.load(std::memory_order_acquire) != nullptr; // all that it wrote is there
    });
  }

private:
  struct seat {
    std::atomic<part_type> part; // begin() sets it, and the core clears it at the end
    void* with;
  };

  // What another core does for ever: sleeps until it has a part.
  static void work(unsigned core) noexcept {
    const clock time;
    exec::executor none{time::clock_ref(time)}; // nothing runs on it
    exec::interrupt_source bell(none);
    idle_source idle;
    seat& mine = seats[core];
    set_interrupt_sink(&bell);
    while (true) {
      (void)bell.poll(); // first: a ring from here on ends the wait
      if (const part_type part = mine.part.load(std::memory_order_acquire)) {
        part(mine.with, core);
        set_interrupt_sink(&bell); // the part had its own
        mine.part.store(nullptr, std::memory_order_release);
        continue;
      }
      idle.wait(time::instant::max());
    }
  }

  static constinit inline seat seats[max_cores]{};
  static constinit inline std::size_t running = 0; // core 0's; 0 before the start
};

// The machine::mmio_mapper of such a board: a card that starts again, in a program's second call,
// finds its registers mapped. map_mmio panics on some of them then, though nothing would change.
struct mmio_again {
  volatile void* operator()(phys_addr phys, std::uint64_t size) const noexcept {
    std::uint64_t page = phys.value & ~std::uint64_t{4095};
    while (page < phys.value + size && x86_64::page_uncached(page))
      page += 4096;
    if (size != 0 && page >= phys.value + size)
      return reinterpret_cast<volatile void*>(phys.value);
    return map_mmio(phys, size);
  }
};
static_assert(machine::mmio_mapper<mmio_again>);

namespace detail {
// What another core has below its network. Made on that core. The board's clock is platform::clock.
class core_below {
public:
  core_below(auto& board, std::size_t /*core*/) noexcept : loop_(time::clock_ref(board.loop())) {
    set_interrupt_sink(&interrupts_);
  }
  ~core_below() { set_interrupt_sink(nullptr); }
  core_below(const core_below&) = delete;
  core_below& operator=(const core_below&) = delete;

  [[nodiscard]] exec::executor& loop() noexcept { return loop_; }
  [[nodiscard]] platform::entropy& entropy() noexcept { return entropy_; }
  bool poll() noexcept { return interrupts_.poll(); }
  void wait(time::instant deadline) noexcept { idle_.wait(deadline); }

private:
  exec::executor loop_;
  exec::interrupt_source interrupts_{loop_};
  idle_source idle_;
  platform::entropy entropy_;
};
template <class Board>
struct core_of {
  using type = core_below;
};
template <class Board>
  requires requires { typename Board::other_core; }
struct core_of<Board> {
  using type = typename Board::other_core;
};
// What a board of many cores is made of: the board itself, or the one that it names for them.
template <class Board>
struct made_of {
  using type = Board;
};
template <class Board>
  requires requires { typename Board::on_every_core; }
struct made_of<Board> {
  using type = typename Board::on_every_core;
};
} // namespace detail

// See the top of this file. `Board` is a net::board whose interrupts go to a sink that its poll()
// asks, as platform::set_interrupt_sink has it, and that maps registers with `mmio_again`. One
// with another clock than platform::clock names its `other_core`, which sleeps by that clock. One
// that has another form for several cores names it `on_every_core` (hv::board), and this is made of
// that. One for a program at a time.
template <class Board>
class multicore : public detail::made_of<Board>::type {
  using below = typename detail::made_of<Board>::type;

public:
  using below::below;
  using core_type = typename detail::core_of<below>::type;

  [[nodiscard]] static std::size_t cores() noexcept { return platform::cores(); }
  static std::size_t start_cores(std::size_t most) noexcept { return core_crew::start(most); }
  static void begin(std::size_t core, core_crew::part_type part, void* with) noexcept {
    core_crew::begin(core, part, with);
  }
  void rest() noexcept {
    while (core_crew::busy()) // each is about to return
      cpu::pause();
  }
  static void ring(std::size_t core) noexcept { core_crew::ring(core); }
};

} // namespace vtr::platform
