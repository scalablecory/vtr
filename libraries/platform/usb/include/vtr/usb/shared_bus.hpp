// One controller for several hubs, and for root ports beside them, each brought up by a task of
// its own.
//
// Two things belong to a whole bus and not to a hub or a port. One device at a time may be in
// the Default state (USB 2.0 9.1.1.3), where it answers at address 0 whoever asks: of two there,
// one would be taken for the other. And no two devices may have the same address: a request to
// the one would reach the other. `shared_bus<H>` keeps both for the controller H. It is a
// host_controller itself, which hubs and class drivers take in the controller's place:
//
//   usb::shared_bus bus(controller);
//   usb::hub_device hub(bus, timers, pool);
//   auto port = controller.root_port(3);
//   co_await usb::enumerate_root(bus, port, timers, 0, scratch, device, stop);
//
// enumerate_root and the hubs' enumerate_port take address 0 before they reset their port, and
// let it go when the device has its address or has been turned off. Meanwhile the others wait,
// and look again every `bus_poll`. One that ends early (an error, a cancel, a coroutine frame
// that is refused) may leave its device at address 0. If it is on a hub, the port is written
// down, and the next one to take address 0 first has that hub turn it off, or fails when the hub
// does not. On a root port the controller's driver sees to it at the next reset (enumerate.hpp).
//
// Addresses: 0 asks for the highest one that is free, any other is given if nobody has it. It is
// in use until it is given back. A hub does so for its ports: when a port is enumerated again,
// with forget(port), when it is started again, and when it is destroyed; hub_watcher calls
// forget() once its sink's disconnected() has ended. The address of a device on a root port is
// given back by the program, with give_back(). Nothing may use a `device` whose address was
// given back: the next device may have it, and would get what is sent. So a hub is started again
// only after it was enumerated again, and its hub_device destroyed only once the hub is gone, or
// its ports are off: a device that is still on would share its address with the next one. Nor is
// it destroyed while it is busy(): another's turn may be asking it to turn a port off.
//
// Everything on the controller has to go through the one bus. What uses the controller itself
// beside it is not seen, and neither is a second shared_bus.
//
// It allocates nothing but its coroutines' frames. The controller outlives it, and it outlives
// the hubs on it. All of it runs on one core.
#pragma once

#include <cstdint>
#include <optional>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/hub.hpp>
#include <vtr/usb/usb.hpp>

namespace vtr::usb {

// How often a task that waits for address 0 looks again.
inline constexpr time::duration bus_poll = time::milliseconds(10);

// The controller H, with who may be at address 0 and which addresses are in use.
template <host_controller H>
class shared_bus {
public:
  static constexpr bool translates_transactions = usb::translates_transactions<H>;

  explicit shared_bus(H& controller) noexcept : h_(&controller) {}
  shared_bus(const shared_bus&) = delete;
  shared_bus& operator=(const shared_bus&) = delete;

  // As a host_controller: the controller's own.
  void submit(transfer& request) noexcept { h_->submit(request); }
  bool poll() noexcept { return h_->poll(); }
  [[nodiscard]] H& controller() const noexcept { return *h_; }

  [[nodiscard]] bool in_use(std::uint8_t address) const noexcept {
    return address <= max_address && (used_[address / 64] >> (address % 64) & 1) != 0;
  }
  // The device that had `address` is gone, and nothing uses its `device` any more. 0 is nobody's.
  void give_back(std::uint8_t address) noexcept;

  // --- for hub_device, enumerate and enumerate_root only -----------------------------------

  // Address 0 for one enumeration, once hold() has given it. It ends when the device gets its
  // address, or with this object.
  class turn {
  public:
    explicit turn(shared_bus& bus) noexcept : bus_(&bus), number_(bus.turn_) {}
    turn(const turn&) = delete;
    turn& operator=(const turn&) = delete;
    ~turn() {
      if (bus_ != nullptr && !given())
        bus_->end_turn();
    }
    // Whether the device got its address.
    [[nodiscard]] bool given() const noexcept { return bus_->turn_ != number_; }
    // The turn goes on without this object.
    void pass_on() noexcept { bus_ = nullptr; }

  private:
    shared_bus* bus_;
    std::uint32_t number_;
  };

  // Waits for address 0 and takes it. If a hub left a device there, it is asked to turn the port
  // off first, unless the caller's reset does it: that is its own port (`port` of the hub with
  // the control pipe `hub`), or the hub is what was on that port, at address `mine`. The caller
  // makes a `turn` of it at once. Errors: canceled, or what the hub answered, in which case the
  // next one asks again. A hub that is gone has no port to turn off.
  template <io::timer_service T>
  [[gnu::noinline]] task<io::result<void>> hold(T& timers, const pipe* hub, std::uint8_t port,
                                                std::uint8_t mine, io::cancel_token stop);
  // `address`, or for 0 the highest one that is free. `mine` is one that the caller gives back
  // before it is given anew. invalid_argument for one in use or over max_address,
  // no_buffer_space when all are in use.
  [[nodiscard]] io::result<std::uint8_t> choose(std::uint8_t address,
                                                std::uint8_t mine = 0) const noexcept;
  // The turn's device may be at address 0 from now on, on this port of the hub with this
  // control pipe, until it is given an address or turned_off().
  void left_at(pipe& hub, std::uint8_t port) noexcept;
  void turned_off() noexcept { port_ = 0; }
  // Whether a hub's device may be at address 0; and whether it is this hub's, on that port.
  [[nodiscard]] bool owed() const noexcept { return port_ != 0; }
  [[nodiscard]] bool owes(const pipe* hub, std::uint8_t port) const noexcept {
    return port_ != 0 && hub_ == hub && port_ == port;
  }
  // Whether whoever has the turn is asking a hub to turn a port off: through this control pipe,
  // or the hub at `address`.
  [[nodiscard]] bool asks(const pipe* hub) const noexcept { return asking_ && hub_ == hub; }
  [[nodiscard]] bool asks(std::uint8_t address) const noexcept {
    return asking_ && copy_.address == address;
  }
  // Where given() writes the address too, for as long as the turn lasts.
  void write_to(std::uint8_t& out_address) noexcept { entry_ = &out_address; }
  // enumerate(): the turn's device has `address` now.
  void given(std::uint8_t address) noexcept;
  // The hub with this control pipe is driven from now on: what it owes is asked for through it.
  void hub_starts(pipe& hub) noexcept {
    if (copy_.address == hub.address)
      hub_ = &hub;
  }
  // It is driven no more, and its `device` may go: what it owes is asked for through a copy of
  // the pipe. Not while asks().
  void hub_leaves(const pipe* hub) noexcept;

private:
  void end_turn() noexcept {
    held_ = asking_ = false;
    entry_ = nullptr;
    ++turn_;
  }

  H* h_;
  std::uint64_t used_[2] = {1, 0}; // bit n: address n is in use (0 is never given)
  pipe* hub_ = nullptr;            // with port_: the hub to ask, through its own control pipe
  std::uint8_t* entry_ = nullptr;  // the turn's (write_to)
  pipe copy_{};                    // of *hub_, for when that is gone
  std::uint32_t turn_ = 0;         // counts the turns, so that one knows whether it has ended
  std::uint8_t port_ = 0;          // the hub's port whose device may be at address 0, or 0
  bool held_ = false;              // a turn is on
  bool asking_ = false;            // the hub is asked to turn port_ off
};

// Waits for a device on root port `root` as reset_root_port does, resets the port and gives the
// device `address`, or for 0 the highest one that is free. `found.address` is that address, in
// use from then on even if what comes after fails, and 0 for a device that got none. The address of
// the port's former device has been given back before. Errors: reset_root_port's and enumerate's;
// invalid_argument for an address in use; no_buffer_space with all in use; and those of a hub
// that does not turn off a port it left at address 0.
template <host_controller H, root_hub Root, io::timer_service T>
[[gnu::noinline]] task<io::result<void>>
enumerate_root(shared_bus<H>& bus, Root& root, T& timers, std::uint8_t address, vtr::lease& scratch,
               device& found, io::cancel_token stop,
               time::duration connect_limit = root_connect_limit);

} // namespace vtr::usb

#include <vtr/usb/detail/shared_bus_impl.hpp> // IWYU pragma: export
