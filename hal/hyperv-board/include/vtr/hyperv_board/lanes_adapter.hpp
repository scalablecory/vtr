// The adapter of a machine on Hyper-V with a channel for each processor (decision 0292), as
// net::run_on_every_core takes its card: network_adapter.hpp, and which cores have a channel.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/hyperv/kept_lanes.hpp>
#include <vtr/hyperv/netvsc_further.hpp>
#include <vtr/hyperv_board/network_adapter.hpp>

namespace vtr::hyperv {

// The first processor's handle. hv::lanes_board makes it.
class lanes_adapter : public adapter_handle<kept_lanes> {
public:
  using adapter_handle::adapter_handle;
  using lane_type = netvsc_further; // another processor's

  // Another number: an adapter has started, and has_lane() may say something else.
  [[nodiscard]] std::uint64_t starts() const noexcept { return below().adapters(); }
  // Whether that core sends and receives on its own channel with the last adapter that started.
  [[nodiscard]] bool has_lane(std::size_t core) const noexcept {
    return below().driver().lane_of(static_cast<std::uint16_t>(core)) == core;
  }
};

} // namespace vtr::hyperv
