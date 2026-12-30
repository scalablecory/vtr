// How long this program waits for a server, by its own time: what it stands still itself, since
// others have the processors, is no time of the server's. A deadline by the clock would be over
// when the program goes on, and the answer that has come meanwhile would never be read.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace load {

// Requests cancellation of `late` when it has waited `much`, unless it is destroyed first. It
// counts in steps, and a step that ends late is one step. Both outlive it, and it never moves.
class patience : vtr::exec::timer {
public:
  static constexpr vtr::time::duration step = vtr::time::milliseconds(100);

  patience(vtr::exec::executor& loop, vtr::io::cancel_source& late,
           vtr::time::duration much) noexcept
      : loop_(&loop), late_(&late), left_(std::max<std::int64_t>(much.ns / step.ns, 1)) {
    on_fire = &fired;
    loop.arm(*this, loop.now() + step);
  }
  patience(const patience&) = delete;
  patience& operator=(const patience&) = delete;
  ~patience() { loop_->disarm(*this); }

  [[nodiscard]] bool ended() const noexcept { return left_ == 0; }

private:
  static void fired(vtr::exec::timer* which) noexcept {
    auto* const self = static_cast<patience*>(which);
    if (--self->left_ == 0)
      self->late_->request_cancel();
    else
      self->loop_->arm(*self, self->loop_->now() + step);
  }

  vtr::exec::executor* loop_;
  vtr::io::cancel_source* late_;
  std::int64_t left_; // steps
};

} // namespace load
