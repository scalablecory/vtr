// asking_idle: a core's sleep that asks its channels first (vmbus_interrupts::before_sleep), so
// that the host interrupts the core for the network's packets only while it sleeps. For a program
// that runs its own loop over an idle_source; hv::guest does the same by itself.
//
// Made before the first channel is attached to `interrupts`. Every loop that the core runs
// afterwards sleeps through one: an idle source that is used by itself sleeps through packets.
#pragma once

#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv {

// `Idle` with that question before each wait. Both arguments outlive it.
template <io::blocking_event_source Idle>
class asking_idle {
public:
  asking_idle(Idle& idle, vmbus_interrupts& interrupts) noexcept
      : idle_(&idle), interrupts_(&interrupts) {
    interrupts.asks_before_sleep();
  }
  bool poll() noexcept { return idle_->poll(); }
  void wait(time::instant deadline) noexcept {
    if (interrupts_->before_sleep())
      idle_->wait(deadline);
  }

private:
  Idle* idle_;
  vmbus_interrupts* interrupts_;
};

} // namespace vtr::hyperv
