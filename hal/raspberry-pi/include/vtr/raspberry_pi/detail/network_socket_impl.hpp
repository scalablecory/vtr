// The bodies of network_socket.hpp's network_socket. Its declaration and contracts are in
// `../network_socket.hpp`, which includes this file at its end.
#pragma once

#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/raspberry_pi/network_socket.hpp>

namespace vtr::raspberry_pi {

template <class Port, class Board, io::timer_service T, class Adapter>
void network_socket<Port, Board, T, Adapter>::start() {
  if constexpr (requires { driver_.use_address(io::mac_address{}); }) {
    (void)board_->check();
    const auto own = board_->firmware().mac_address();
    if (!own)
      detail::raise_firmware(own.error());
    driver_.use_address({*own});
  }
}

template <class Port, class Board, io::timer_service T, class Adapter>
bool network_socket<Port, Board, T, Adapter>::connected(
    usb::socket at, const usb::device& found, std::span<const std::byte> configuration) noexcept {
  if (has_ || !Adapter::takes(found, configuration))
    return false;
  dev_ = found;
  at_ = at;
  has_ = true;
  in_a_row_ = 0;
  retry_at_ = {};
  return true;
}

template <class Port, class Board, io::timer_service T, class Adapter>
task<void> network_socket<Port, Board, T, Adapter>::disconnected(usb::socket at) {
  if (!has_ || at != at_)
    co_return;     // one that was left alone
  leaving_ = true; // until the end, also when a frame is refused and this is called again
  while (attempt_ != nullptr) {
    attempt_->source().request_cancel();
    co_await io::pause_until(*timers_, timers_->now() + usb::bus_poll, {});
  }
  for (;;) {
    auto off = driver_.detach({});
    if (co_await std::move(off))
      break;
    co_await io::pause_until(*timers_, timers_->now() + usb::bus_poll, {});
  }
  has_ = leaving_ = false;
  last_failure_ = io::error::not_connected;
}

template <class Port, class Board, io::timer_service T, class Adapter>
task<void> network_socket<Port, Board, T, Adapter>::run(io::cancel_token stop) {
  if (kept_up_)
    vtr::panic("pi::network_socket: run() while it runs: usb::sockets does it for the program");
  struct running {
    bool* it;
    explicit running(bool& of) noexcept : it(&of) { of = true; }
    running(const running&) = delete;
    running& operator=(const running&) = delete;
    ~running() { *it = false; }
  } const now(kept_up_);
  co_await when_all(follow(stop), keep_up(stop));
}

template <class Port, class Board, io::timer_service T, class Adapter>
task<bool> network_socket<Port, Board, T, Adapter>::started(io::cancel_token stop) {
  while (!running()) {
    if (stop.requested())
      co_return false;
    co_await io::pause_until(*timers_, timers_->now() + look_period, stop);
  }
  co_return true;
}

template <class Port, class Board, io::timer_service T, class Adapter>
task<void> network_socket<Port, Board, T, Adapter>::follow(io::cancel_token stop) {
  while (!stop.requested()) {
    try {
      auto reading = driver_.run(stop);
      co_await std::move(reading);
    } catch (const vtr::out_of_space&) { // the driver's frame: again after the wait
    }
    // It ends at once for an adapter that tells nothing of its cable: the next one may.
    co_await io::pause_until(*timers_, timers_->now() + retry_period, stop);
  }
}

template <class Port, class Board, io::timer_service T, class Adapter>
task<void> network_socket<Port, Board, T, Adapter>::keep_up(io::cancel_token stop) {
  while (!stop.requested()) {
    if (present() && !running() && timers_->now() >= retry_at_) {
      io::result<void> r = std::unexpected(io::error::no_buffer_space);
      try {
        auto one = attempt(stop);
        r = co_await std::move(one);
      } catch (const vtr::out_of_space&) { // a frame was refused
      }
      if (r) {
        ++stats_.starts;
        in_a_row_ = 0;
      } else if (present() && !stop.requested()) { // not for want of the chip, or of time
        failed(r.error());
      }
    }
    co_await io::pause_until(*timers_, timers_->now() + look_period, stop);
  }
}

template <class Port, class Board, io::timer_service T, class Adapter>
task<io::result<void>> network_socket<Port, Board, T, Adapter>::attempt(io::cancel_token stop) {
  io::linked_cancel_source request(stop);
  struct at_work {
    io::linked_cancel_source** at;
    at_work(io::linked_cancel_source*& now, io::linked_cancel_source& mine) noexcept : at(&now) {
      now = &mine;
    }
    at_work(const at_work&) = delete;
    at_work& operator=(const at_work&) = delete;
    ~at_work() { *at = nullptr; }
  } const working(attempt_, request);
  stranger_ = false;
  // Each step in a frame of its own, one after the other: Clang may make a task that is awaited
  // where it is called a part of this one.
  auto off = driver_.detach(request.token()); // what the last start left, or a chip that was lost
  if (const auto r = co_await std::move(off); !r)
    co_return r;
  vtr::lease scratch = buffers_.try_acquire();
  if (scratch.empty())
    co_return std::unexpected(io::error::no_buffer_space);
  auto finding = Adapter::finder::find(*usb_, *timers_, dev_, scratch, request.token());
  const auto function = co_await std::move(finding);
  if (!function) {
    stranger_ = Adapter::others_look_like_it && function.error() == io::error::unsupported;
    co_return std::unexpected(function.error());
  }
  auto starting = driver_.start(dev_, *function, std::move(scratch), request.token());
  const auto started = co_await std::move(starting);
  stranger_ = !started && started.error() == io::error::address_unavailable;
  co_return started;
}

template <class Port, class Board, io::timer_service T, class Adapter>
void network_socket<Port, Board, T, Adapter>::failed(io::error why) noexcept {
  ++stats_.failures;
  last_failure_ = why;
  retry_at_ = timers_->now() + retry_period;
  if (stranger_) {
    has_ = false;
    ++stats_.refused;
    wish_ = usb::wish::offers; // another one may wait
    return;
  }
  // A reset helps against neither want of memory nor want of an address.
  if (why == io::error::no_buffer_space || why == io::error::invalid_argument)
    return;
  if (++in_a_row_ == failures_before_reset) {
    in_a_row_ = 0;
    ++stats_.resets;
    wish_ = usb::wish::reset;
  }
}

} // namespace vtr::raspberry_pi
