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
#include <vtr/lan95xx/lan95xx.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/hub_path.hpp>
#include <vtr/usb/recovery.hpp>

// guide: socket
// The network socket of a Pi 3B: a chip on the hub that is on the board's one USB port.
template <class Host>
struct network_socket {
  using executor = vtr::exec::executor;
  using pool = vtr::buffer_pool;
  using card_type = vtr::lan95xx::device<Host, executor>;
  using path_type = vtr::usb::cdc::hub_path<Host, executor, pool, vtr::lan95xx::function_finder>;

  card_type card;                                                         // sends and receives
  path_type path;                                                         // finds it on the hub
  vtr::usb::cdc::supervisor<card_type, path_type, executor, pool> keeper; // starts it, again too

  network_socket(Host& usb, executor& loop, pool& buffers)
      : card(usb, loop), path(usb, loop, buffers), keeper(card, path, loop, buffers) {}
};
// guide: end

// guide: wake
// The frame that wakes a PC: to everybody, six bytes of 0xff and sixteen times its own address.
template <class Card>
void call(Card& card, vtr::buffer_pool& buffers, const vtr::io::mac_address& who) {
  namespace ethernet = vtr::ethernet;
  constexpr auto everybody = vtr::io::mac_address::broadcast();
  constexpr std::uint16_t wake_up = 0x0842;
  vtr::lease frame = buffers.try_acquire();
  if (frame.empty())
    return; // the next call has better luck
  const std::span<std::byte> bytes = frame.append(ethernet::header_size + 17 * 6);
  ethernet::write(bytes, {everybody, card.mac(), wake_up});
  std::byte* place = &bytes[ethernet::header_size];
  ethernet::store_mac(place, everybody);
  for (int i = 0; i < 16; ++i)
    ethernet::store_mac(place += 6, who);
  (void)card.try_transmit(std::move(frame));
}

// Calls once a second, until `stop`.
template <class Card>
vtr::task<void> keep_calling(Card& card, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
                             vtr::io::mac_address who, vtr::io::cancel_token stop) {
  while (!stop.requested()) {
    try {
      if (card.link_up())
        call(card, buffers, who);
    } catch (const vtr::failure&) { // the chip is gone: the keeper brings it back
    }
    (void)co_await loop.sleep_for(vtr::time::seconds(1), stop);
  }
}

// Waits for a frame from `who`, until `stop`.
template <class Card>
vtr::task<void> hear(Card& card, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
                     vtr::io::mac_address who, vtr::io::cancel_token stop, bool& awake) {
  while (!stop.requested()) {
    try {
      const auto got = co_await card.receive(buffers.try_acquire(), stop);
      if (got.status && vtr::ethernet::load_mac(&got.buffer.bytes()[6]) == who) {
        awake = true;
        co_return;
      }
      continue;
    } catch (const vtr::failure&) { // the chip is gone, or not up yet
    }
    (void)co_await loop.sleep_for(vtr::time::milliseconds(100), stop);
  }
}

inline vtr::task<void> pause(vtr::exec::executor& loop, vtr::time::duration time,
                             vtr::io::cancel_token stop) {
  (void)co_await loop.sleep_for(time, stop);
}

// Whether `who` is awake within a minute. It must not be running before: any frame counts.
template <class Socket>
vtr::task<bool> wake(Socket& socket, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
                     vtr::io::mac_address who) {
  // Start the chip afresh: a frame may wait in it since the last call, and would count.
  (void)co_await socket.card.detach({});
  bool awake = false;
  vtr::io::cancel_source stop; // the first task that ends stops the others
  const auto until = stop.token();
  co_await vtr::exec::when_any(stop, socket.keeper.run(until), socket.card.run(until),
                               keep_calling(socket.card, buffers, loop, who, until),
                               hear(socket.card, buffers, loop, who, until, awake),
                               pause(loop, vtr::time::seconds(60), until));
  co_return awake;
}
// guide: end
