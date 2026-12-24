// The driver's fixture as next_port_contract asks for it (vtr/usb/testing/next_port.hpp): run()
// counts the turns of the loop and disturbs one of them. For the tests of what an enumeration
// leaves to the next one.
#pragma once

#include "fixture.hpp"

#include <functional>
#include <utility>

namespace xt {

inline constexpr unsigned first_port = usb2_port, second_port = usb2_port + 1;

// The fixture with a run() that is disturbed at a turn.
struct counted : fixture {
  int turns = 0;
  bool run(task<void> t, int at = -1, const std::function<void()>& disturb = {}) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    for (turns = 0; !hook.done; ++turns) {
      if (turns == 100'000)
        return false;
      if (turns == at)
        disturb();
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= dev.step();
      progress |= drv.poll();
      if (progress)
        continue;
      const time::instant next = ex.next_timer();
      if (next == time::instant::max())
        return false;
      w.wait(next);
    }
    return true;
  }
  lease buffer() { return pool.try_acquire(); }
  // Resets root port `port` and enumerates its device.
  task<io::result<void>> at_root(unsigned port, std::uint8_t address, lease& scratch,
                                 usb::device& into, io::cancel_token stop) {
    auto at = drv.root_port(port);
    const auto s = co_await usb::reset_root_port(at, ex, stop);
    if (!s)
      co_return std::unexpected(s.error());
    co_return co_await usb::enumerate(drv, ex, *s, address, scratch, into, stop);
  }
};

} // namespace xt
