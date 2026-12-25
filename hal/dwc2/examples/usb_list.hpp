// Says what is plugged into the USB sockets of a board whose one USB port has a hub on it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/error.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/hid_keyboard.hpp>
#include <vtr/usb/hub.hpp>
#include <vtr/usb/mass_storage.hpp>

// guide: list
using print_function = void (*)(const char*, ...);

inline const char* text(vtr::io::error e) { return to_string(e).data(); } // ends in a zero

inline const char* kind_of(std::span<const std::byte> configuration) {
  if (vtr::usb::hid::find_keyboard(configuration))
    return "a keyboard";
  if (vtr::usb::msc::find_storage(configuration))
    return "a stick or a disk";
  return "something else";
}

// Tells of each device on `hub`, which has started. False: the hub was lost meanwhile.
template <class Hub>
vtr::task<bool> list_sockets(Hub& hub, print_function print) {
  vtr::lease scratch = hub.acquire();
  for (std::uint8_t socket = 1; socket <= hub.ports(); ++socket) {
    vtr::usb::device device;
    const auto address = static_cast<std::uint8_t>(socket + 1); // the hub has 1
    auto met = co_await hub.enumerate_port(socket, address, scratch, device, {});
    if (!hub.host().port().enabled) {
      print("the hub is gone\n");
      co_return false;
    }
    if (!met && met.error() == vtr::io::error::not_connected)
      continue; // nothing is plugged in
    if (met) {
      const auto read =
          co_await vtr::usb::read_configuration(hub.host(), hub.timers(), device, 0, scratch, {});
      if (!read)
        met = std::unexpected(read.error());
    }
    if (met)
      print("socket %u: %04x:%04x, %s\n", socket, device.descriptor.vendor,
            device.descriptor.product, kind_of(scratch.bytes()));
    else
      print("socket %u: %s\n", socket, text(met.error()));
  }
  co_return true;
}

// Gives the hub on the board its address and starts it. `board` stays where it is while the hub
// is used.
template <class Hub>
vtr::task<vtr::io::result<void>> start_hub(Hub& hub, vtr::usb::device& board) {
  const auto speed = co_await vtr::usb::reset_root_port(hub.host(), hub.timers(), {});
  if (!speed)
    co_return std::unexpected(speed.error());
  vtr::lease scratch = hub.acquire();
  const auto met =
      co_await vtr::usb::enumerate(hub.host(), hub.timers(), *speed, 1, scratch, board, {});
  scratch.reset();
  if (!met)
    co_return met;
  co_return co_await hub.start(board, {});
}
// guide: end
