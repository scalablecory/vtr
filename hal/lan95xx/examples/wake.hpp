// Wakes a PC over a Raspberry Pi 3B's network socket, and says whether it woke up.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/sockets.hpp>

// guide: beside
// Runs `work`, and beside it the Pi's USB sockets with the network socket on them.
vtr::task<void> with_network(auto& usb, auto& network, vtr::exec::executor& time,
                             vtr::buffer_pool& buffers, vtr::task<void> work) {
  vtr::usb::sockets sockets(usb, time, buffers, network); // finds the chip
  vtr::io::cancel_source done;                            // the work has ended: so do the others
  co_await vtr::exec::when_any(done, sockets.run(done.token()), network.run(done.token()),
                               std::move(work));
}
// guide: end

// guide: wake
// The frame that wakes a PC: to everybody, six bytes of 0xff and sixteen times its own address.
void call(auto& network, vtr::buffer_pool& buffers, const vtr::io::mac_address& who) {
  namespace ethernet = vtr::ethernet;
  constexpr auto everybody = vtr::io::mac_address::broadcast();
  constexpr std::uint16_t wake_up = 0x0842;
  vtr::lease frame = buffers.try_acquire();
  if (frame.empty())
    return; // the next call has better luck
  const std::span<std::byte> bytes = frame.append(ethernet::header_size + 17 * 6);
  ethernet::write(bytes, {everybody, network.mac(), wake_up});
  std::byte* place = &bytes[ethernet::header_size];
  ethernet::store_mac(place, everybody);
  for (int i = 0; i < 16; ++i)
    ethernet::store_mac(place += 6, who);
  (void)network.try_transmit(std::move(frame));
}

struct attempt {
  bool called = false, awake = false;
};

// Calls once a second, until `stop`.
vtr::task<void> keep_calling(auto& network, vtr::buffer_pool& buffers, vtr::exec::executor& time,
                             vtr::io::mac_address who, vtr::io::cancel_token stop, attempt& now) {
  // What has waited in the chip since the last time is heard now, and does not count.
  (void)co_await time.sleep_for(vtr::time::milliseconds(100), stop);
  while (!stop.requested()) {
    try {
      if (network.link_up()) {
        call(network, buffers, who);
        now.called = true;
      }
    } catch (const vtr::failure&) { // the chip is gone: network.run() brings it back
    }
    (void)co_await time.sleep_for(vtr::time::seconds(1), stop);
  }
}

// Waits for a frame from `who`, until `stop`.
vtr::task<void> hear(auto& network, vtr::buffer_pool& buffers, vtr::exec::executor& time,
                     vtr::io::mac_address who, vtr::io::cancel_token stop, attempt& now) {
  while (!stop.requested()) {
    try {
      const auto got = co_await network.receive(buffers.try_acquire(), stop);
      if (got.status && now.called && vtr::ethernet::load_mac(&got.buffer.bytes()[6]) == who) {
        now.awake = true;
        co_return;
      }
      continue;
    } catch (const vtr::failure&) { // the chip is gone, or not up yet
    }
    (void)co_await time.sleep_for(vtr::time::milliseconds(100), stop);
  }
}

inline vtr::task<void> pause(vtr::exec::executor& time, vtr::time::duration how_long,
                             vtr::io::cancel_token stop) {
  (void)co_await time.sleep_for(how_long, stop);
}

// Whether `who` is awake within a minute. It must not be running before: any frame counts.
vtr::task<bool> wake(auto& network, vtr::buffer_pool& buffers, vtr::exec::executor& time,
                     vtr::io::mac_address who) {
  attempt now;
  vtr::io::cancel_source over; // the first task that ends stops the others
  const auto stop = over.token();
  co_await vtr::exec::when_any(over, keep_calling(network, buffers, time, who, stop, now),
                               hear(network, buffers, time, who, stop, now),
                               pause(time, vtr::time::seconds(60), stop));
  co_return now.awake;
}
// guide: end
