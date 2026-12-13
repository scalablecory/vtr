// Test helper: keeps an executor's timer heap full until a given instant. pass(), called by
// a test's run loop after fire_timers() and before run_ready(), arms its own timers (due
// at `until`) in every free slot, so a slot a timer frees is taken before any task can arm
// into it: a task whose own timer just fired finds the heap full too. At `until` its
// timers fire and it stops refilling, so the heap is free again. Not for production code.
#pragma once

#include <vector>
#include <vtr/exec/executor.hpp>

namespace vtr::exec::testing {

class heap_filler {
public:
  heap_filler(executor& ex, time::instant until)
      : ex_(&ex), until_(until), t_(ex.timer_capacity()) {
    for (auto& t : t_)
      t.on_fire = [](timer*) noexcept {};
  }
  heap_filler(const heap_filler&) = delete;
  heap_filler& operator=(const heap_filler&) = delete;
  ~heap_filler() {
    for (auto& t : t_)
      ex_->disarm(t);
  }
  void pass() noexcept {
    if (ex_->now() >= until_)
      return;
    for (auto& t : t_)
      if (!t.armed() && !ex_->arm(t, until_))
        break;
  }
  [[nodiscard]] bool filling() const noexcept { return ex_->now() < until_; }

private:
  executor* ex_;
  time::instant until_;
  std::vector<timer> t_;
};

} // namespace vtr::exec::testing
