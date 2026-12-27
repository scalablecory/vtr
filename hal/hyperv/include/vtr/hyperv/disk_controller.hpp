// The disk controller of a program that has its machine (guest.hpp):
//
//   hv::disk_controller controller(vm);
//   co_await controller.start();                        // in the program
//   hv::storvsc_disk disk(controller, {.lun = 1});
//   co_await disk.open(vm);
//
// It takes its memory from the machine, whose run() stops it. `storvsc` (storvsc.hpp) does the
// work, and stays for a program that has a bus and memory of its own.
#pragma once

#include <cstddef>
#include <optional>
#include <vtr/coro/task.hpp>
#include <vtr/hyperv/device.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/storvsc.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/hyperv/vmbus_message.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv {

// What a controller takes from its machine, and how long it waits for a disk.
struct controller_options {
  std::size_t ring_pages = 16; // of each of its two rings
  time::duration request_timeout = time::seconds(180);
  // start() panics on what this refuses: less than two pages, and more than the bus can share.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return ring_pages >= 2 && ring_pages <= gpadl_pages_max / 2 && request_timeout.ns >= 4;
  }
};

// One controller; its disks are `storvsc_disk`s. Its machine is made before it.
class disk_controller final : public storvsc, public device {
public:
  explicit disk_controller(guest& vm) noexcept;

  // Starts the first controller that the host offers, or the one behind `offer`, for a machine
  // with several: `vm.bus().find_offer(scsi_class, 1)`.
  // Throws: as storvsc::start, but for a silent host `io_failure`
  // (`guest_error::controller_silent`); the same kind (`no_controller`) where there is none;
  // `out_of_space` without memory.
  task<void> start(controller_options options = {});
  task<void> start(std::optional<channel_offer> offer, controller_options options = {});

private:
  task<void> begin(bool first, std::optional<channel_offer> offer, controller_options options);
  bool poll_device() noexcept override { return poll(); }
  task<void> give_back() override;
  [[nodiscard]] bool waits_in_vain() const noexcept override { return host_silent(); }
};

} // namespace vtr::hyperv
