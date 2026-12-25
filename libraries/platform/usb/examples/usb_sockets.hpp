// Says what is plugged in and where, in any socket and behind hubs, and reads whichever stick is
// there. The controller is anything that usb::sockets takes.
#pragma once

#include <array>
#include <cstddef>
#include <cstdio>
#include <span>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/sockets.hpp>
#include <vtr/usb/stick.hpp>

// guide: doorman
struct doorman {
  void connected(vtr::usb::socket at, const vtr::usb::device& found,
                 std::span<const std::byte> configuration) {
    std::printf("%s in %s\n", vtr::usb::name_of(found, configuration), vtr::usb::text(at).c_str());
  }
  void disconnected(vtr::usb::socket at) {
    std::printf("nothing in %s\n", vtr::usb::text(at).c_str());
  }
  void failed(vtr::usb::socket at, vtr::io::error) {
    std::printf("the device in %s does not work\n", vtr::usb::text(at).c_str());
  }
};
// guide: end

// guide: reading
// Reads whichever stick is plugged in, once a second.
template <class Stick>
vtr::task<void> keep_reading(Stick& stick, vtr::exec::executor& time, vtr::io::cancel_token stop) {
  alignas(64) static std::array<std::byte, 4096> memory;
  bool ready = false;
  while (co_await time.sleep_for(vtr::time::milliseconds(1000), stop)) {
    if (!ready) {
      const auto found = co_await stick.find_medium(stop);
      ready = found.has_value();
      if (ready)
        std::printf("reading the stick in %s\n", vtr::usb::text(stick.at()).c_str());
      continue;
    }
    try {
      const auto got = co_await stick.read_blocks(0, 1, vtr::lease::borrow(memory), stop);
      // got.buffer has the block, if got.status says so.
    } catch (const vtr::io_failure& failed) {
      std::printf("the stick: %s\n", failed.what());
      ready = false;
    }
  }
}
// guide: end

// guide: together
// The controller writes into these: make a `static` one.
template <class Host>
struct everything {
  vtr::paged_buffer_pool<> buffers{2048};
  doorman door;
  vtr::usb::stick<Host, vtr::exec::executor> stick;
  vtr::usb::sockets<Host, vtr::exec::executor, doorman, decltype(stick)> usb;

  everything(Host& host, vtr::exec::executor& time)
      : stick(host, time), usb(host, time, buffers, door, stick) {}

  vtr::task<void> run(vtr::exec::executor& time, vtr::io::cancel_source& stop) {
    co_await vtr::exec::when_any(stop, usb.run(stop.token()),
                                 keep_reading(stick, time, stop.token()));
  }
};
// guide: end
