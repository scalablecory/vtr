// What another processor than the first has on the simulated host (testing/board.hpp) when each has
// a channel of the network adapter: its own synthetic interrupts, which the host sends to it alone.
//
// The simulated host works only when core 0 looks. What this core sends, and tells the host of, is
// on the cable at that core's next look, up to 250 ms later when it sleeps; a real host takes it
// at once. A test that measures when another core's frame leaves lets core 0 wake each millisecond.
//
// Not for images.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/kept_lanes.hpp>
#include <vtr/hyperv/netvsc_further.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/testing/hypervisor_model.hpp>
#include <vtr/hyperv/testing/vmbus_host.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>

namespace vtr::hyperv::testing {

// Made and destroyed on its core. After join() that one polls until lane().idle().
class lanes_core_part {
public:
  // `Board` is made of testing::lanes_board, and has ring(core).
  template <class Board>
  lanes_core_part(Board& on, std::size_t core, vtr::exec::executor& loop)
      : ring_([&on, core] { on.ring(core); }), host_(&on.host), adapter_(&on.lanes()), core_(core),
        loop_(&loop) {
    processor_.on_interrupt = ring_;
    host_->processors[vp()] = &processor_;
    interrupts_.enable_source(vmbus_source, 0x40);
    channels_.asks_before_sleep();
  }
  ~lanes_core_part() { host_->processors.erase(vp()); }
  lanes_core_part(const lanes_core_part&) = delete;
  lanes_core_part& operator=(const lanes_core_part&) = delete;

  [[nodiscard]] netvsc_further& lane() noexcept { return adapter_->lane(core_); }
  void join() noexcept { adapter_->join(core_, *loop_, channels_, vp()); }
  bool poll() noexcept {
    const bool any = channels_.poll();
    return lane().poll() || any;
  }
  // As hv::lanes_core asks: with_cores calls it before each sleep.
  [[nodiscard]] bool before_sleep() noexcept { return channels_.before_sleep(); }

private:
  [[nodiscard]] std::uint32_t vp() const noexcept { return static_cast<std::uint32_t>(core_); }

  std::function<void()> ring_;
  vmbus_host* host_;
  kept_lanes* adapter_;
  std::size_t core_;
  vtr::exec::executor* loop_;
  hypervisor processor_;
  std::vector<page> pages_{2};
  basic_synic<access> interrupts_{{.privileges = ~std::uint64_t{0}, .direct_timers = true},
                                  pages_[0],
                                  pages_[1],
                                  {&processor_}};
  vmbus_interrupts channels_{
      interrupts_, [](void* self) noexcept { static_cast<lanes_core_part*>(self)->ring_(); }, this};
};

} // namespace vtr::hyperv::testing
