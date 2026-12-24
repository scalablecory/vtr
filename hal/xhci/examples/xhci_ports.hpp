// What is plugged into the ports of an xHCI controller, for the bench and for a board.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/exec/executor.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/hid_keyboard.hpp>
#include <vtr/usb/hub.hpp>
#include <vtr/usb/mass_storage.hpp>
#include <vtr/xhci/xhci.hpp>

// guide: meet
// `canceled` without a `stop` is a device that did not answer within 5 seconds.
inline std::unexpected<vtr::io::error> failed(vtr::io::error why,
                                              const vtr::io::cancel_token& stop) {
  const bool silent = why == vtr::io::error::canceled && !stop.requested();
  return std::unexpected(silent ? vtr::io::error::timed_out : why);
}

// Resets a port, gives the device in it an address and reads into `scratch` what it can do.
// `not_connected`: the port is empty. A device that was in use there has to be started again.
template <class Controller>
vtr::task<vtr::io::result<void>> meet(Controller& controller, vtr::exec::executor& time,
                                      unsigned port, vtr::usb::device& device, vtr::lease& scratch,
                                      vtr::io::cancel_token stop = {}) {
  auto root = controller.root_port(port);
  const auto speed = co_await vtr::usb::reset_root_port(root, time, stop, vtr::time::duration{});
  if (!speed)
    co_return failed(speed.error(), stop);
  const auto address = static_cast<std::uint8_t>(port); // no two ports share one
  if (const auto known =
          co_await vtr::usb::enumerate(controller, time, *speed, address, scratch, device, stop);
      !known)
    co_return failed(known.error(), stop);
  const auto read =
      co_await vtr::usb::read_configuration(controller, time, device, 0, scratch, stop);
  if (!read)
    co_return failed(read.error(), stop);
  co_return vtr::io::result<void>{};
}
// guide: end

// `plugged_in` is mirrored in demo/guides_demo.cpp of platforms/aarch64-kernel and of
// platforms/x86_64-uefi: change all three.
// guide: ports
struct plugged_in {
  unsigned port, usb_version; // 2 or 3
  std::uint16_t vendor, product;
  std::string_view kind; // or why it did not say
};

inline std::string_view kind_of(const vtr::usb::device& device,
                                std::span<const std::byte> configuration) {
  if (device.descriptor.device_class == 9)
    return "a hub";
  if (vtr::usb::hid::find_keyboard(configuration))
    return "a keyboard";
  if (vtr::usb::msc::find_storage(configuration))
    return "a stick or a disk";
  return "something else";
}

// Tells `show` about each port with something in it. Afterwards `controller.ready()` says
// whether the controller still runs. A device that a port notices only after the 200 ms here
// is missing from the list, without a word.
template <class Controller>
vtr::task<void> show_ports(Controller& controller, vtr::exec::executor& time, vtr::lease& scratch,
                           void (*show)(const plugged_in&)) {
  co_await time.sleep_for(vtr::time::milliseconds(200));
  for (unsigned port = 1; port <= controller.ports(); ++port) {
    vtr::usb::device device;
    const auto met = co_await meet(controller, time, port, device, scratch);
    if (!met && met.error() == vtr::io::error::not_connected)
      continue;
    show({port, controller.port_major(port), device.descriptor.vendor, device.descriptor.product,
          met ? kind_of(device, scratch.bytes()) : to_string(met.error())});
  }
}
// guide: end
