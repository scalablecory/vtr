// A virtual machine that listens to its network until somebody chooses "Shut Down" or "Restart" in
// Hyper-V. The program itself: it runs on the simulated host of hyperv_adapter.cpp, and in the
// image of hyperv_life.cpp.
#pragma once

#include <array>
#include <cstddef>
#include <vtr/exec/with_scope.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/kept_adapter.hpp>
#include <vtr/hyperv/shutdown.hpp>
#include <vtr/io/link_change.hpp>

// guide: adapter
namespace hv = vtr::hyperv;

using print_line = void (*)(const char* format, ...);

// Tells of each frame until `stop`. The adapter may be taken away meanwhile, and another added.
inline vtr::task<void> tell_frames(hv::kept_adapter& card, print_line print,
                                   vtr::io::cancel_token stop) {
  static std::array<std::byte, 2048> buffer;
  try {
    while (!stop.requested()) {
      const auto got = co_await card.receive(vtr::lease::borrow(buffer), stop);
      if (got.status) // or it was longer than the buffer, or we are to stop
        print("a frame of %u bytes\n", static_cast<unsigned>(got.buffer.size()));
    }
  } catch (const vtr::io_failure& lost) {
    print("no network until the next start: %s\n", lost.what()); // the machine goes on without
  }
}

inline vtr::task<void> tell_cable(hv::kept_adapter& card, vtr::exec::executor& loop,
                                  print_line print, vtr::io::cancel_token stop) {
  try {
    while (const auto in = co_await vtr::io::link_change(card, loop, stop)) {
      const auto& mac = card.mac().bytes;
      if (*in)
        print("the network is there, as ...:%02x:%02x\n", static_cast<unsigned>(mac[4]),
              static_cast<unsigned>(mac[5]));
      else
        print("no network: %s\n", card.why_gone());
    }
  } catch (const vtr::io_failure&) {
    // There is none until the next start, as tell_frames says.
  }
}

inline vtr::task<hv::power_wish> live_until_told(hv::guest& vm, hv::kept_adapter& card,
                                                 print_line print, vtr::exec::open_scope& beside) {
  beside.start(tell_frames(card, print, beside.token()));
  beside.start(tell_cable(card, vm.loop(), print, beside.token()));
  const hv::power_wish wish = co_await hv::shutdown_requested(vm);
  beside.cancel();
  co_return wish;
}

// Until somebody chooses "Shut Down" or "Restart" in Hyper-V, and nothing else ends it. Whoever
// calls this has promised to do it then: the host has our yes.
inline vtr::task<hv::power_wish> live(hv::guest& vm, hv::kept_adapter& card, print_line print) {
  co_return co_await vtr::exec::with_scope(
      [&](vtr::exec::open_scope& beside) { return live_until_told(vm, card, print, beside); });
}
// guide: end
