// read_host_time for a program that has its machine (guest.hpp).
#include <vtr/core/failure.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/time_sync.hpp>

namespace vtr::hyperv {

namespace {
constexpr time::duration clock_patience = time::seconds(10);
}

// A conversion boundary: the bus's timeout gets the name of the clock.
task<host_time> read_host_time(guest& vm) {
  std::optional<host_time>& told = vm.told_time();
  if (told)
    co_return *told;
  const device_place place = vm.first(time_sync_class);
  if (!place.offer)
    raise<io_failure>(guest_error::no_clock);
  lease rings = vm.pages(time_sync_ring_bytes / shared_page_bytes);
  try {
    told = co_await read_host_time(vm.loop(), vm.bus(), vm.interrupts(), *place.offer,
                                   std::move(rings), vm.vp(), vm.loop().now() + clock_patience);
  } catch (const io_failure& why) {
    if (!why.is(error::host_timeout))
      throw;
  }
  vm.heard(told.has_value());
  if (!told)
    raise<io_failure>(guest_error::clock_silent);
  co_return *told;
}

} // namespace vtr::hyperv
