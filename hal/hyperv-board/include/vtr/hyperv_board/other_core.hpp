// What another virtual processor than the first has below its network, when a program runs on every
// core of a machine on Hyper-V (net::run_on_every_core): a loop on the machine's clock, which
// sleeps on this processor's own synthetic timer. board.hpp names it for the board of many cores
// that a platform makes of hv::board (platform::multicore).
//
// The bus and the network adapter stay the first processor's: the host interrupts that one alone.
//
// For an image only.
#pragma once

#include <cstddef>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/machine.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/time/time.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace vtr::hyperv {

// Made, used and destroyed on its own processor, whose interrupt sink it is meanwhile. It takes
// four pages from the page heap.
class other_core {
public:
  // `clock` is the machine's, which outlives this. Throws: `out_of_space` without memory.
  explicit other_core(const reference_clock& clock)
      : interrupts_(offered_, pages_[0], pages_[1]), idle_(offered_, clock, interrupts_),
        loop_(time::clock_ref(clock)) {
    x86_64::set_interrupt_sink(&arrivals_);
  }
  // A board made of hv::board makes it so. `Board` has the machine's clock().
  template <class Board>
  other_core(Board& on, std::size_t /*core*/) : other_core(on.clock()) {}
  ~other_core() { x86_64::set_interrupt_sink(nullptr); }
  other_core(const other_core&) = delete;
  other_core& operator=(const other_core&) = delete;

  [[nodiscard]] exec::executor& loop() noexcept { return loop_; }
  [[nodiscard]] x86_64::cpu_entropy& entropy() noexcept { return entropy_; }
  bool poll() noexcept { return arrivals_.poll(); }
  void wait(time::instant deadline) noexcept { idle_.wait(deadline); }

private:
  features offered_ = require_hyperv();
  detail::system_pages pages_;
  synic interrupts_;
  idle_source idle_;
  exec::executor loop_;
  exec::interrupt_source arrivals_{loop_};
  x86_64::cpu_entropy entropy_;
};

} // namespace vtr::hyperv
