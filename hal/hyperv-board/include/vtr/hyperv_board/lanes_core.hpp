// What another virtual processor than the first has below its network when each has a channel of
// the network adapter (hv::lanes_board, decision 0292): other_core.hpp, with the interrupts of its
// own channel, which the host sends to this processor alone.
//
// For an image only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/hyperv/kept_lanes.hpp>
#include <vtr/hyperv/netvsc_further.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/hyperv/vmbus_message.hpp>
#include <vtr/hyperv_board/other_core.hpp>
#include <vtr/time/time.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace vtr::hyperv {

// As other_core. After join() its loop polls until lane().idle(), and the board outlives it.
class lanes_core : public other_core {
public:
  // `Board` is made of lanes_board, and has ring(core). Throws: as other_core.
  template <class Board>
  lanes_core(Board& on, std::size_t core)
      : other_core(on, core), core_(core), on_(&on),
        ring_([](void* board, std::size_t number) noexcept {
          static_cast<Board*>(board)->ring(number);
        }),
        adapter_(&on.adapter()) {
    interrupts_.enable_source(vmbus_source, static_cast<std::uint8_t>(x86_64::msi_vector_base));
    channels_.asks_before_sleep(); // wait() does
  }

  [[nodiscard]] netvsc_further& lane() noexcept { return adapter_->lane(core_); }
  void join() noexcept { adapter_->join(core_, loop(), channels_, vp_index(offered_)); }

  bool poll() noexcept {
    bool any = other_core::poll();
    any |= channels_.poll();
    return lane().poll() || any;
  }
  // Every sleep of the core goes through it, else the channel's packets wake nobody. It returns at
  // once when one came since the last poll().
  void wait(time::instant deadline) noexcept {
    if (channels_.before_sleep())
      other_core::wait(deadline);
  }

private:
  std::size_t core_;
  void* on_;
  void (*ring_)(void* board, std::size_t core) noexcept;
  kept_lanes* adapter_;
  // Woken when the first processor finds that the channel has ended.
  vmbus_interrupts channels_{interrupts_,
                             [](void* self) noexcept {
                               const auto& mine = *static_cast<const lanes_core*>(self);
                               mine.ring_(mine.on_, mine.core_);
                             },
                             this};
};

} // namespace vtr::hyperv
