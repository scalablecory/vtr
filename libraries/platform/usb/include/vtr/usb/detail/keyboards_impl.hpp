// The bodies of usb::keyboards' member functions. Their declarations and contracts are in
// `../keyboards.hpp`, which includes this file at its end.
#pragma once

#include <vtr/usb/keyboards.hpp>

namespace vtr::usb {

template <host_controller H, io::timer_service T>
bool keyboards<H, T>::connected(socket at, const device& found,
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
  ++stats_.retries;
  refused_ = true;
  return false;
}

template <host_controller H, io::timer_service T>
auto keyboards<H, T>::find(socket at) noexcept -> node* {
  node* found = nullptr;
  nodes_.for_each([&](node& one) {
    if (one.at == at)
      found = &one;
  });
  return found;
}

template <host_controller H, io::timer_service T>
task<void> keyboards<H, T>::disconnected(socket at) {
  while (node* one = find(at)) {
    one->stop.request_cancel();
    co_await io::pause_until(*timers_, timers_->now() + bus_poll, {});
  }
}

template <host_controller H, io::timer_service T>
task<void> keyboards<H, T>::close() {
  while (tasks_.running != 0) {
    nodes_.for_each([](node& one) { one.stop.request_cancel(); });
    co_await io::pause_until(*timers_, timers_->now() + bus_poll, {});
  }
}

template <host_controller H, io::timer_service T>
task<bool> keyboards<H, T>::begin(node& one, const hid::keyboard_function& function) {
  lease scratch = buffers_.try_acquire();
  if (scratch.capacity() < hid::max_report_packet)
    co_return false;
  auto start = one.keys.start(one.dev, function, std::move(scratch), one.stop.token());
  const auto started = co_await std::move(start);
  co_return started.has_value();
}

template <host_controller H, io::timer_service T>
task<void> keyboards<H, T>::serve(socket at, device found, hid::keyboard_function function) {
  node one(*this, at, found);
  while (!one.stop.requested()) {
    try {
      auto start = begin(one, function);
      const bool started = co_await std::move(start);
      lease buffer = started ? buffers_.try_acquire() : lease{};
      if (buffer.capacity() >= hid::max_report_packet) {
        auto reading = one.keys.run(one.stop.token(), std::move(buffer),
                                    [&one]() noexcept { one.all->collect(one); });
        co_await std::move(reading);
        co_return; // it was told to stop, or the controller has stopped
      }
    } catch (const vtr::out_of_space&) { // no frame for the start
    }
    ++stats_.retries;
    co_await io::pause_until(*timers_, timers_->now() + retry_period, one.stop.token());
  }
}

template <host_controller H, io::timer_service T>
void keyboards<H, T>::collect(node& from) noexcept {
  while (const auto event = from.keys.next()) {
    if (!event->pressed)
      continue;
    ++stats_.keys;
    if (count_ == room) {
      ++stats_.dropped;
      continue;
    }
    queue_[(first_ + count_) % room] = {event->usage, event->modifiers, event->ascii, from.at};
    ++count_;
  }
  if (count_ != 0 && waiter_ != nullptr)
    waiter_->source().request_cancel();
}

template <host_controller H, io::timer_service T>
task<io::result<key>> keyboards<H, T>::pressed(io::cancel_token stop) {
  if (waiter_ != nullptr)
    co_return std::unexpected(io::error::no_buffer_space);
  while (count_ == 0) {
    if (stop.requested())
      co_return std::unexpected(io::error::canceled);
    io::linked_cancel_source woken(stop);
    struct waiting_now {
      io::linked_cancel_source** at;
      ~waiting_now() { *at = nullptr; }
    } const now{&waiter_};
    waiter_ = &woken;
    // The hour is no limit: the loop goes on.
    co_await io::pause_until(*timers_, timers_->now() + time::seconds(3600), woken.token());
  }
  const key next = queue_[first_];
  first_ = (first_ + 1) % room;
  --count_;
  co_return next;
}

} // namespace vtr::usb
