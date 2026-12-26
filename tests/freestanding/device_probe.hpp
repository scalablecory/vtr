// What device_probe.cpp and raspberry_pi_probe.cpp both start devices with.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/usb/keyboards.hpp>
#include <vtr/usb/sockets.hpp>

namespace device_probe {

// A machine whose devices see memory as the processor does.
struct same_memory {
  static vtr::phys_addr phys_of(const void* at) noexcept {
    return vtr::phys_addr{reinterpret_cast<std::uintptr_t>(at)};
  }
  static constexpr bool coherent = true;
  static void clean(std::span<const std::byte>) noexcept {}
  static void invalidate(std::span<const std::byte>) noexcept {}
};

struct line_gate {
  static void open(unsigned) noexcept {}
};

template <class Card>
vtr::task<void> first_frame(Card& card, vtr::exec::executor& time, vtr::buffer_pool& buffers) {
  (void)co_await vtr::io::link_change(card, time);
  auto got = co_await card.receive(buffers.try_acquire());
  if (got.status.has_value())
    (void)card.try_transmit(std::move(got.buffer));
}

// Under usb::sockets, on any controller.
template <class Usb>
vtr::task<void> first_key(Usb& usb, vtr::exec::executor& time, vtr::buffer_pool& buffers) {
  vtr::usb::keyboards keys(usb, time, buffers);
  vtr::usb::sockets sockets(usb, time, buffers, keys);
  vtr::io::cancel_source stop;
  vtr::exec::task_scope beside(time);
  beside.spawn(sockets.run(stop.token()));
  (void)co_await keys.pressed();
  stop.request_cancel();
  co_await beside.join();
  co_await keys.close();
}

} // namespace device_probe
