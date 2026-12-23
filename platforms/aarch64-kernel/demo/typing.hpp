// The keyboard part of the USB demos (usb_demo.cpp, xhci_demo.cpp): a boot keyboard brought up
// on an enumerated device, and the three keys that a test types through QEMU's monitor.
#pragma once

#include <cstddef>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/hid_keyboard.hpp>

namespace demo {

// Starts `keys` (a usb::hid::keyboard over `hc`) on `dev`, says "<who>: keyboard ready for
// keys" and waits up to 20 s for three characters. True when they are "vtr". `keys` and `dev`
// outlive the call.
template <class Host, class Executor, class Keyboard>
vtr::task<bool> typed_vtr(const char* who, Host& hc, Executor& ex, Keyboard& keys,
                          vtr::usb::device& dev, vtr::lease scratch) {
  using vtr::platform::print;
  if (!co_await vtr::usb::read_configuration(hc, ex, dev, 0, scratch, {}))
    co_return false;
  const auto function = vtr::usb::hid::find_keyboard(scratch.bytes());
  if (!function) {
    print("%s: no boot keyboard interface\n", who);
    co_return false;
  }
  if (auto r = co_await keys.start(dev, *function, std::move(scratch), {}); !r) {
    print("%s: keyboard start failed (%d)\n", who, static_cast<int>(r.error()));
    co_return false;
  }
  vtr::io::cancel_source stop;
  vtr::exec::task_scope s(ex);
  s.spawn(keys.run(stop.token()));
  print("%s: keyboard ready for keys\n", who);
  char typed[16]{};
  std::size_t count = 0;
  const auto end = ex.now() + vtr::time::seconds(20);
  while (count < 3 && ex.now() < end) {
    co_await ex.sleep_for(vtr::time::milliseconds(10));
    while (auto e = keys.next())
      if (e->pressed && e->ascii != 0 && count < sizeof(typed) - 1)
        typed[count++] = e->ascii;
  }
  stop.request_cancel();
  co_await s.join();
  print("%s: typed '%s', %llu reports\n", who, typed,
        static_cast<unsigned long long>(keys.stats().reports));
  co_return count == 3 && typed[0] == 'v' && typed[1] == 't' && typed[2] == 'r';
}

} // namespace demo
