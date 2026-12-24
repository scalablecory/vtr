// What every USB device goes through before anything else, for the other examples.
#pragma once

#include <vtr/exec/executor.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/host.hpp>

// guide: meet
// Waits up to two seconds for a device on the controller's own port, gives it address 1 and
// leaves in `scratch` what its first configuration offers. `device` and the memory of `scratch`
// stay where they are for as long as the device is used.
template <vtr::usb::host_controller Host>
vtr::task<vtr::io::result<void>> meet(Host& host, vtr::exec::executor& time,
                                      vtr::usb::device& device, vtr::lease& scratch,
                                      vtr::io::cancel_token stop) {
  const auto speed = co_await vtr::usb::reset_root_port(host, time, stop);
  if (!speed)
    co_return std::unexpected(speed.error());
  if (const auto known = co_await vtr::usb::enumerate(host, time, *speed, 1, scratch, device, stop);
      !known)
    co_return known;
  const auto read = co_await vtr::usb::read_configuration(host, time, device, 0, scratch, stop);
  if (!read)
    co_return std::unexpected(read.error());
  co_return vtr::io::result<void>{};
}
// guide: end
