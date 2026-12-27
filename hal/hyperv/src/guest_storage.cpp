// The disk controller and its disks for a program that has its machine (guest.hpp). Two
// conversion boundaries: a timeout gets the name of who did not answer.
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/storvsc.hpp>

namespace vtr::hyperv {

storvsc::storvsc(guest& vm) noexcept : storvsc(vm.loop(), vm.bus(), vm.interrupts()) {}

task<void> storvsc::start(device_place place, storvsc_options options) {
  VTR_ASSERT(options.valid());
  if (!place.offer)
    raise<io_failure>(guest_error::no_controller);
  guest& vm = *place.machine;
  lease rings = vm.pages(2 * options.ring_pages);
  bool answered = false;
  try {
    (void)co_await start(*place.offer, std::move(rings),
                         {.vp = vm.vp(),
                          .out_ring_bytes = options.ring_pages * shared_page_bytes,
                          .request_timeout = options.request_timeout});
    answered = true;
  } catch (const io_failure& why) {
    if (!why.is(error::host_timeout))
      throw;
  }
  vm.heard(answered);
  if (!answered)
    raise<io_failure>(guest_error::controller_silent);
}

task<void> storvsc_disk::open(guest& vm) {
  lease scratch = vm.pages(1);
  bool answered = false;
  try {
    (void)co_await open(std::move(scratch));
    answered = true;
  } catch (const io_failure& why) {
    if (!why.is(errc::timed_out))
      throw;
  }
  vm.heard(answered);
  if (!answered)
    raise<io_failure>(guest_error::disk_silent);
}

} // namespace vtr::hyperv
