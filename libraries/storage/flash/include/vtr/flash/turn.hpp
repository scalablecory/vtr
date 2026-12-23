// How a driver gives its operations turns on the part: a sync::semaphore of one, whose
// waiters are served in order, taken for each piece and given back by a `turn`.
//
//   if (auto got = co_await turns.acquire(token); !got)
//     ...; // canceled: nothing was sent
//   flash::turn held(turns);
#pragma once

#include <vtr/sync/sync.hpp>

namespace vtr::flash {

// Gives a unit of `turns`, which its maker has acquired, back when it is destroyed.
class turn {
public:
  explicit turn(sync::semaphore& turns) noexcept : turns_(&turns) {}
  turn(const turn&) = delete;
  turn& operator=(const turn&) = delete;
  ~turn() { turns_->release(); }

private:
  sync::semaphore* turns_;
};

} // namespace vtr::flash
