// The disk controller and its disks for a program that has its machine (disk_controller.hpp). Two
// conversion boundaries: a timeout gets the name of who did not answer.
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/hyperv/disk_controller.hpp>

namespace vtr::hyperv {

namespace {
// Both frames are taken by the call.
task<void> drop(task<lease> stopping) { (void)co_await std::move(stopping); }
} // namespace

disk_controller::disk_controller(guest& vm) noexcept
    : storvsc(vm.loop(), vm.bus(), vm.interrupts()), device(vm) {}

task<void> disk_controller::give_back() { return drop(stop()); }

task<void> disk_controller::start(controller_options options) { return begin(true, {}, options); }
task<void> disk_controller::start(std::optional<channel_offer> offer, controller_options options) {
  return begin(false, offer, options);
}

task<void> disk_controller::begin(bool first, std::optional<channel_offer> offer,
                                  controller_options options) {
  VTR_ASSERT(options.valid());
  if (first) // looked up here, as start() may be called before the bus is joined
    offer = vm_->first(scsi_class);
  if (!offer)
    raise<io_failure>(guest_error::no_controller);
  expect_stop();
  lease rings = vm_->pages(2 * options.ring_pages);
  bool answered = false;
  try {
    (void)co_await storvsc::start(*offer, std::move(rings),
                                  {.vp = vm_->vp(),
                                   .out_ring_bytes = options.ring_pages * shared_page_bytes,
                                   .request_timeout = options.request_timeout});
    answered = true;
  } catch (const io_failure& why) {
    if (!why.is(error::host_timeout))
      throw;
  }
  vm_->heard(answered);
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
