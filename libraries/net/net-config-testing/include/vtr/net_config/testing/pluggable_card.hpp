// The network card of the program's own machine (office.hpp): a packet device over a simulated
// one, whose cable can be out. Nothing passes in either direction then.
#pragma once

#include <coroutine>
#include <cstddef>
#include <optional>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/io/packet.hpp>
#include <vtr/sim/devices.hpp>

namespace vtr::net::testing {

// `port` must outlive this. Failures are the port's.
class pluggable_card {
public:
  using frame = io::completion<std::size_t>;
  // What `receive` gives to be awaited, at once: a task, as an awaiter that owns it.
  class next_frame {
  public:
    explicit next_frame(task<frame> work) noexcept
        : work_(std::move(work)), wait_(std::move(work_).operator co_await()) {}
    bool await_ready() noexcept { return wait_.await_ready(); }
    auto await_suspend(std::coroutine_handle<> caller) noexcept {
      return wait_.await_suspend(caller);
    }
    frame await_resume() { return wait_.await_resume(); }

  private:
    task<frame> work_;
    decltype(std::declval<task<frame>>().operator co_await()) wait_;
  };

  explicit pluggable_card(sim::packet_port& port) noexcept : port_(&port) {}

  // The next frame that comes while the cable is in: the others are lost.
  next_frame receive(lease buffer, io::cancel_token stop = {}) {
    return next_frame(next_in(std::move(buffer), stop));
  }
  // Takes the frame as a card does that nobody told of its cable: without one it is lost.
  io::outcome<void> try_transmit(lease sent) {
    return plugged_ ? port_->try_transmit(std::move(sent)) : io::outcome<void>{};
  }
  // Its places, for a machine with several cores (net::many_core_board).
  [[nodiscard]] std::size_t tx_places() const noexcept { return port_->tx_places(); }
  [[nodiscard]] std::size_t tx_in_flight() const noexcept { return port_->tx_in_flight(); }
  // With the cable out too: a card's queue stays full then.
  [[nodiscard]] bool has_room(std::size_t frames) const noexcept { return port_->has_room(frames); }
  [[nodiscard]] io::mac_address mac() const noexcept { return port_->mac(); }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    return port_->capabilities();
  }

  // Pulls the cable out, and puts it back. Each may be called twice.
  void unplug() noexcept { plugged_ = false; }
  void plug_in() noexcept { plugged_ = true; }
  // The card itself breaks, for good, and says so.
  void fail() noexcept {
    port_->fail();
    failed_ = true;
  }

  // For io::link_change and net::machine, which look at the cable: whether it was in at the last
  // look, the state now if it is another, and whether the card still works.
  [[nodiscard]] bool link_up() const noexcept { return seen_; }
  std::optional<bool> link_changed() noexcept {
    if (seen_ == plugged_)
      return std::nullopt;
    return seen_ = plugged_;
  }
  [[nodiscard]] bool ready() const noexcept { return !failed_; }

  // The frames on the cable: with it out, those that came as far as its end are counted, and
  // those that the machine sent are not.
  [[nodiscard]] const sim::packet_port::stats_t& stats() const noexcept { return port_->stats(); }

private:
  task<frame> next_in(lease buffer, io::cancel_token stop) {
    while (true) {
      frame got = co_await port_->receive(std::move(buffer), stop);
      if (plugged_ || !got.status)
        co_return got;
      buffer = std::move(got.buffer);
      buffer.clear();
    }
  }

  sim::packet_port* port_;
  bool plugged_ = true;
  bool seen_ = true;    // the cable's state at the last look
  bool failed_ = false; // fail() was called
};
static_assert(io::bounded_packet_device<pluggable_card> && io::link_device<pluggable_card>);

} // namespace vtr::net::testing
