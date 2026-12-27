// What the tests of usb::any_keyboard and usb::any_scanner share: the simulated controller with two
// keyboards behind a hub, and a program's loop on virtual time.
#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

namespace any_bench {

using vtr::time::milliseconds;
using vtr::time::seconds;
using vtr::usb::testing::hub_model;
using vtr::usb::testing::keyboard_model;

inline constexpr std::uint8_t key_a = 0x04, key_1 = 0x1e, key_0 = 0x27, enter = 0x28, escape = 0x29,
                              backspace = 0x2a, f1 = 0x3a, num_lock = 0x53, pad_enter = 0x58,
                              pad_1 = 0x59, pad_0 = 0x62;
inline constexpr std::uint8_t left_control = 0x01, left_shift = 0x02, left_alt = 0x04;

// The simulated controller, which can stop.
struct host : vtr::usb::testing::sim_host {
  bool on = true;
  [[nodiscard]] bool ready() const noexcept { return on; }
};

inline std::uint8_t key_of(char c) {
  if (c == '0')
    return key_0;
  if (c >= '1' && c <= '9')
    return static_cast<std::uint8_t>(key_1 + (c - '1'));
  return c == '\n' ? enter : static_cast<std::uint8_t>(key_a + (c - 'a'));
}
// Types digits, small letters and Enters.
inline void type(keyboard_model& on, std::string_view what) {
  for (const char c : what)
    on.type(key_of(c));
}

// A hub with two keyboards or scanners, and a program's loop.
template <class Part>
struct bench_of {
  bench_of() {
    hub.plug(1, &first);
    hub.plug(3, &second);
    port.attach(&hub);
  }
  vtr::sim::world world{};
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  host port;
  hub_model hub{4};
  keyboard_model first, second;
  vtr::fixed_buffer_pool<2048, 8> buffers{};
  Part part{port, time, buffers};

  // Runs `work` once both are met and have settled, and closes.
  void run(vtr::task<void> work) {
    world.after(seconds(900), [] { vtr::panic("a wait of this test never ended"); });
    vtr::exec::run(time, whole(std::move(work)), world, port);
    CHECK_EQ(part.count(), 0u);
    CHECK_EQ(buffers.available(), 8u);
    port.shutdown();
  }
  vtr::task<void> whole(vtr::task<void> work) {
    part.start();
    co_await sleep(seconds(5));
    co_await std::move(work);
    co_await part.close();
  }
  vtr::task<void> sleep(vtr::time::duration t) {
    co_await vtr::io::pause_until(time, time.now() + t, {});
  }
};

} // namespace any_bench
