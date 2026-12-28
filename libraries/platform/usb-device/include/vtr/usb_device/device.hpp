// A USB device over any controller (USB 2.0, chapter 9; decision 0280): it answers the host's
// requests, takes an address and a configuration, and hands what concerns the function to it. For
// those who build a device. Text on a cable, finished, is serial.hpp.
//
//   my_controller cable(...);                       // controller.hpp
//   usb_device::serial<> text(who, clock);          // a function
//   usb_device::device device(cable, text);
//   device.connect();
//   ... device.poll() when the controller interrupts, and after a call to the function
//
// One configuration, at full speed, that takes its power from the cable. No alternate settings, no
// remote wake-up, no isochronous endpoints.
//
// What the host sends is not trusted. A request that is not known, that is about something the
// device does not have, or that has a length that does not fit is refused with a STALL, and
// changes nothing. No request makes the device wait or allocate: it keeps the one that runs, and
// a new one ends it.
//
// It allocates nothing and has no coroutine.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/usb/usb.hpp>
#include <vtr/usb_device/controller.hpp>
#include <vtr/usb_device/descriptors.hpp>

namespace vtr::usb_device {

// What a function says to a request of its class. `give`: the bytes that the host asked for, alive
// until the next request. `take`: where the host's bytes go, as many as the request has; when they
// are there, accepted() is called.
struct reply {
  // `done`: the request has no data, and was obeyed.
  enum class kind : std::uint8_t { refuse, done, give, take };
  kind what = kind::refuse;
  std::span<const std::byte> bytes{};
  std::span<std::byte> room{};
};

// What a device is for: its descriptors, its endpoints but the control endpoint, and the requests
// of its class. `Controller` is a device_controller, and the function calls it as controller.hpp
// says, for its own endpoints alone.
template <class F, class Controller>
concept device_function = requires(F& f, const F& same, Controller& c, const usb::setup_packet& s,
                                   std::uint8_t n, std::uint8_t size) {
  { same.about() } noexcept -> std::same_as<std::span<const std::byte>>; // the device's bytes
  { same.parts() } noexcept -> std::same_as<std::span<const std::byte>>; // the configuration's
  { same.text(n) } noexcept -> std::same_as<const char*>; // maker_text and so on, or null
  // The host has chosen the configuration: open the endpoints. close(): it has no more; the
  // controller has closed them already.
  { f.open(c) } noexcept -> std::same_as<void>;
  { f.close() } noexcept -> std::same_as<void>;
  { f.asleep(true) } noexcept -> std::same_as<void>;
  // A request of the class. accepted(): the bytes of one that takes some have come.
  { f.request(c, s) } noexcept -> std::same_as<reply>;
  { f.accepted(c, s) } noexcept -> std::same_as<void>;
  // The host has the packet of endpoint `n`; one of `size` bytes has come to it.
  { f.sent(c, n) } noexcept -> std::same_as<void>;
  { f.received(c, n, size) } noexcept -> std::same_as<void>;
  // The end of each poll: what the function wants to do by itself.
  { f.go_on(c) } noexcept -> std::same_as<void>;
};

// How far the host has come with the device (9.1.1).
enum class stage : std::uint8_t {
  away,       // no computer has reset the bus since connect(): a charger, or no cable
  met,        // it was reset
  addressed,  // it has an address
  configured, // the function is in use
};

// The device (above). The controller and the function outlive it.
template <class Controller, class Function>
  requires device_controller<Controller> && device_function<Function, Controller>
class device {
public:
  device(Controller& controller, Function& function) noexcept
      : cable_(&controller), function_(&function) {}
  device(const device&) = delete;
  device& operator=(const device&) = delete;

  // The host can see it from now on. disconnect(): the function is closed, and the host sees the
  // device leave.
  void connect() noexcept { cable_->connect(true); }
  void disconnect() noexcept;

  // Takes what has happened. True when anything did.
  bool poll() noexcept;

  [[nodiscard]] stage at() const noexcept { return stage_; }
  // Whether the host sleeps or the cable is out; the two look the same from here.
  [[nodiscard]] bool asleep() const noexcept { return asleep_; }

private:
  // What runs on the control endpoint.
  enum class step : std::uint8_t {
    idle,
    giving, // data to the host; its empty packet ends it, whenever it comes
    given,  // the host has them all, and its empty packet is to come
    taking, // data from the host, into `room_`
    ending, // the empty packet to the host
  };
  // What is given: bytes, or a text as a string descriptor.
  struct source {
    std::span<const std::byte> bytes{};
    const char* text = nullptr;
    std::size_t size = 0;
    [[nodiscard]] std::byte at(std::size_t n) const noexcept;
  };

  void take(const event& e) noexcept;
  void leave_configuration() noexcept;
  void answer(const event& e) noexcept;
  void refuse() noexcept;
  void finish() noexcept;
  void give(const source& what) noexcept;
  void give_more() noexcept;
  void taken(std::uint8_t size) noexcept;
  void ask_function() noexcept;
  // The standard requests: true when it was answered, false to refuse it.
  bool standard() noexcept;
  bool get_descriptor() noexcept;
  bool get_status() noexcept;
  bool set_halt(bool on) noexcept;
  void begin_anew(std::uint16_t interface_number) noexcept;
  bool set_configuration() noexcept;
  bool give_small(std::uint8_t first, std::uint8_t second, std::size_t size) noexcept;
  [[nodiscard]] bool has_interface(std::uint16_t number) const noexcept;
  [[nodiscard]] bool has_endpoint(std::uint16_t address) const noexcept;
  static constexpr std::uint32_t bit_of(std::uint16_t endpoint) noexcept {
    return std::uint32_t{1} << ((endpoint & 0x0f) + ((endpoint & 0x80) != 0 ? 16 : 0));
  }

  Controller* cable_;
  Function* function_;
  usb::setup_packet setup_{};   // the request that runs
  source source_{};             // while giving
  std::span<std::byte> room_{}; // while taking
  std::size_t done_ = 0;        // bytes of either that have been sent or have come
  std::uint32_t halted_ = 0;    // endpoints that the host has halted, as bit_of()
  std::array<std::byte, 2> small_{};
  stage stage_ = stage::away;
  step step_ = step::idle;
  bool asleep_ = false;
  bool last_ = false; // while giving: the packet that ends the data is out
};

} // namespace vtr::usb_device

#include <vtr/usb_device/detail/device_impl.hpp> // IWYU pragma: export
