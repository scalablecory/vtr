// A kitchen timer that works with any clock.
#pragma once

#include <vtr/time/time.hpp>

// guide: timer
class egg_timer {
public:
  egg_timer(vtr::time::clock_ref clock, vtr::time::duration how_long)
      : clock_(clock), ready_(clock.now() + how_long) {}

  [[nodiscard]] bool ready() const { return clock_.now() >= ready_; }
  [[nodiscard]] vtr::time::duration left() const { return ready_ - clock_.now(); }

private:
  vtr::time::clock_ref clock_;
  vtr::time::instant ready_;
};
// guide: end
