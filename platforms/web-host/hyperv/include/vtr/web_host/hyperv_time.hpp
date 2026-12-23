// The time a Hyper-V image starts its clock from: the host's, asked for once at boot, in the
// place of the RTC. The RTC of a Generation 2 VM gives the host's local time and does not name
// the zone, so it is not read as UTC (decision 0209). Shared by the image and its simulated
// twin.
#pragma once

#include <expected>
#include <optional>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/time_sync.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/web_host/hyperv_adapter.hpp>

namespace vtr::web_host::hyperv_guest {

// The host's time, or why there is none (static text).
using time_at_boot = std::expected<vtr::hyperv::host_time, std::string_view>;

// How long the boot waits for it. A host gives it within a few milliseconds.
inline constexpr vtr::time::duration host_time_wait = vtr::time::seconds(2);

// Asks for the time over the connected `bus`, and says on the console where it came from or
// why there is none. `memory` gives the pages that are shared with the host meanwhile
// (hyperv_adapter.hpp's `Memory`).
template <class Memory>
vtr::task<time_at_boot> read_time(vtr::exec::executor& ex, vtr::hyperv::vmbus& bus,
                                  vtr::hyperv::vmbus_interrupts& interrupts, std::uint32_t vp,
                                  Memory memory, print_fn print, vtr::io::cancel_token stop) {
  time_at_boot out = std::unexpected("Hyper-V offers no time service");
  if (const auto offer = bus.find_offer(vtr::hyperv::time_sync_class)) {
    try {
      const auto read = co_await vtr::hyperv::read_host_time(
          ex, bus, interrupts, *offer, memory.take(vtr::hyperv::time_sync_ring_bytes / page_bytes),
          vp, ex.now() + host_time_wait, stop);
      if (read)
        out = *read;
      else
        out = std::unexpected("canceled");
    } catch (const vtr::failure& failed) {
      out = std::unexpected(failed.what());
    }
  }
  if (out)
    print("time: from the Hyper-V host's clock, in place of the RTC\n");
  else
    print("time: none until NTP's: %s\n", out.error().data());
  co_return out;
}

} // namespace vtr::web_host::hyperv_guest
