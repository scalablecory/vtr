// The bodies of usb::keyboards' member functions. Their declarations and contracts are in
// `../keyboards.hpp`, which includes this file at its end.
#pragma once

#include <vtr/usb/keyboards.hpp>

namespace vtr::usb {

template <class Keyboard, class T>
void typed_keys::take(part&, socket at, Keyboard& from, T& /*timers*/) noexcept {
  while (const auto event = from.next()) {
    if (!event->pressed)
      continue;
    ++stats.keys;
    if (count_ == room) {
      ++stats.dropped;
      continue;
    }
    queue_[(first_ + count_) % room] = {event->usage, event->modifiers, event->ascii, at};
    ++count_;
  }
}

template <host_controller H, io::timer_service T, class Typed>
bool keyboards<H, T, Typed>::connected(socket at, const device& found,
                                       std::span<const std::byte> configuration) {
  const auto function = hid::find_keyboard(configuration);
  if (!function)
    return false;
  ++tasks_.running; // before it starts: it may have ended when that returns
  try {
    if (start_detached(serve(at, found, *function), &tasks_))
      return true;
  } catch (const vtr::out_of_space&) { // the same: no memory for a frame
  }
  --tasks_.running;
  ++typed_.stats.retries;
  refused_ = true;
  return false;
}

template <host_controller H, io::timer_service T, class Typed>
auto keyboards<H, T, Typed>::find(socket at) noexcept -> node* {
  node* found = nullptr;
  nodes_.for_each([&](node& one) {
    if (one.at == at)
      found = &one;
  });
  return found;
}

template <host_controller H, io::timer_service T, class Typed>
task<void> keyboards<H, T, Typed>::disconnected(socket at) {
  while (node* one = find(at)) {
    one->stop.request_cancel();
    co_await io::pause_until(*timers_, timers_->now() + bus_poll, {});
  }
}

template <host_controller H, io::timer_service T, class Typed>
task<void> keyboards<H, T, Typed>::close() {
  while (tasks_.running != 0) {
    nodes_.for_each([](node& one) { one.stop.request_cancel(); });
    co_await io::pause_until(*timers_, timers_->now() + bus_poll, {});
  }
}

template <host_controller H, io::timer_service T, class Typed>
task<bool> keyboards<H, T, Typed>::begin(node& one, const hid::keyboard_function& function) {
  lease scratch = buffers_.try_acquire();
  if (scratch.capacity() < hid::max_report_packet)
    co_return false;
  auto start = one.keys.start(one.dev, function, std::move(scratch), one.stop.token());
  const auto started = co_await std::move(start);
  co_return started.has_value();
}

template <host_controller H, io::timer_service T, class Typed>
task<void> keyboards<H, T, Typed>::serve(socket at, device found, hid::keyboard_function function) {
  node one(*this, at, found);
  while (!one.stop.requested()) {
    try {
      auto start = begin(one, function);
      const bool started = co_await std::move(start);
      lease buffer = started ? buffers_.try_acquire() : lease{};
      if (buffer.capacity() >= hid::max_report_packet) {
        if constexpr (requires { typed_.begun(one.part, timers_->now()); })
          typed_.begun(one.part, timers_->now());
        auto reading = one.keys.run(one.stop.token(), std::move(buffer),
                                    [&one]() noexcept { one.all->collect(one); });
        co_await std::move(reading);
        co_return; // it was told to stop, or the controller has stopped
      }
    } catch (const vtr::out_of_space&) { // no frame for the start
    }
    ++typed_.stats.retries;
    co_await io::pause_until(*timers_, timers_->now() + retry_period, one.stop.token());
  }
}

template <host_controller H, io::timer_service T, class Typed>
void keyboards<H, T, Typed>::collect(node& from) noexcept {
  typed_.take(from.part, from.at, from.keys, *timers_);
  if (!typed_.empty())
    wake();
}

template <host_controller H, io::timer_service T, class Typed>
task<io::result<key>> keyboards<H, T, Typed>::pressed(io::cancel_token stop) {
  if (waiter_ != nullptr)
    co_return std::unexpected(io::error::no_buffer_space);
  while (typed_.empty()) {
    if (stop.requested())
      co_return std::unexpected(io::error::canceled);
    io::linked_cancel_source woken(stop);
    const waiting_now now(*this, woken);
    // The hour is no limit: the loop goes on.
    co_await io::pause_until(*timers_, timers_->now() + time::seconds(3600), woken.token());
  }
  const key next = typed_.oldest();
  typed_.pop();
  co_return next;
}

} // namespace vtr::usb
