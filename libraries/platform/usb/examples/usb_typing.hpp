// What is typed on a USB keyboard. usb_typing.cpp runs it on a simulated port, usb_pi.cpp on a
// Raspberry Pi's.
#pragma once

#include "usb_meet.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <vtr/exec/scope.hpp>
#include <vtr/usb/hid_keyboard.hpp>

// guide: typing
// The controller writes into these, so make one that is never destroyed: a `static` one.
template <class Host>
struct keyboard_port {
  alignas(64) std::array<std::byte, 4096> memory{};
  vtr::usb::device device;
  std::optional<vtr::usb::hid::keyboard<Host, vtr::exec::executor>> keys;
};

// Gives `put` each character that is typed, until the keyboard is pulled out (not_connected) or
// `stop` is requested (canceled). `unsupported`: what is plugged in is no keyboard.
template <class Host>
vtr::task<vtr::io::error> typing(Host& host, vtr::exec::executor& time, keyboard_port<Host>& on,
                                 void (*put)(char), vtr::io::cancel_token stop) {
  vtr::lease scratch = vtr::lease::borrow(on.memory);
  if (const auto met = co_await meet(host, time, on.device, scratch, stop); !met)
    co_return met.error();
  const auto found = vtr::usb::hid::find_keyboard(scratch.bytes());
  if (!found)
    co_return vtr::io::error::unsupported;
  auto& keys = on.keys.emplace(host, time); // the one before remembers which keys were down
  if (const auto ready = co_await keys.start(on.device, *found, std::move(scratch), stop); !ready)
    co_return reason(ready.error(), stop);

  vtr::io::cancel_source end;
  vtr::exec::task_scope reading(time);
  reading.spawn(keys.run(end.token()));
  while (host.port().enabled && !stop.requested()) {
    co_await time.sleep_for(vtr::time::milliseconds(10));
    while (const auto key = keys.next())
      if (key->pressed && key->ascii != 0)
        put(key->ascii);
  }
  end.request_cancel(); // run() does not end by itself, not even without a keyboard
  co_await reading.join();
  co_return stop.requested() ? vtr::io::error::canceled : vtr::io::error::not_connected;
}
// guide: end
