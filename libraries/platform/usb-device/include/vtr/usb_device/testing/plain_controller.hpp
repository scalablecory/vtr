// A controller for tests that does what controller.hpp says and nothing else: no registers, no
// time of its own. It stands on a wire (wire.hpp) for the tests of device.hpp and of a function;
// a real controller's driver is tested against a model of its registers. Not for images.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/usb_device/controller.hpp>
#include <vtr/usb_device/testing/wire.hpp>

namespace vtr::usb_device::testing {

// The controller (above): the device's end of a wire, and a device_controller for the program.
class plain_controller final : public port {
public:
  // The next setup packet is told as a doubtful one.
  bool next_is_doubtful = false;
  // Calls that a real driver could not follow: send() with a packet still out, an endpoint that is
  // not open, set_address() after its empty packet was sent. A test expects none.
  unsigned misuses = 0;
  // OUT packets of the other endpoints that it took. A repeated one is not counted.
  unsigned received = 0;

  // The program's side.
  void connect(bool on) noexcept {
    attached_ = on;
    if (!on)
      clear();
  }
  void set_address(std::uint8_t to) noexcept {
    if (of(0x80).ready)
      ++misuses;
    next_address_ = to;
  }
  void open(std::uint8_t endpoint, usb::transfer_type) noexcept {
    of(endpoint) = {};
    of(endpoint).open = true;
  }
  void close() noexcept {
    for (std::size_t n = 0; n < sides_.size(); ++n)
      if (n % 16 != 0)
        sides_[n] = {};
    watched_ = false;
    forget([](const event& e) {
      return (e.what == happened::sent || e.what == happened::received) && (e.endpoint & 0x0f) != 0;
    });
  }
  void send(std::uint8_t endpoint, std::span<const std::byte> bytes) noexcept {
    if (overtaken(endpoint))
      return;
    side& s = of(endpoint);
    if (!s.open || s.ready || bytes.size() > packet_bytes || (endpoint & 0x80) == 0) {
      ++misuses;
      return;
    }
    s.packet.set(bytes);
    s.ready = true;
  }
  void receive(std::uint8_t endpoint) noexcept {
    if (overtaken(endpoint))
      return;
    side& s = of(endpoint);
    if (!s.open || (endpoint & 0x80) != 0)
      ++misuses;
    else
      s.ready = true;
  }
  void read(std::uint8_t endpoint, std::span<std::byte> out) noexcept {
    const side& s = of(endpoint);
    if (s.ready || out.size() > s.packet.size)
      ++misuses;
    std::copy_n(s.packet.bytes.begin(), std::min(out.size(), packet_bytes), out.begin());
  }
  void stall(std::uint8_t endpoint) noexcept {
    if (!overtaken(endpoint))
      of(endpoint).stalled = true;
  }
  void unstall(std::uint8_t endpoint) noexcept {
    of(endpoint).stalled = false;
    of(endpoint).data1 = false;
  }
  bool revoke(std::uint8_t endpoint) noexcept {
    side& s = of(endpoint);
    if (s.going || !s.ready)
      return false;
    s.ready = false;
    return true;
  }
  void watch_frames(bool on) noexcept { watched_ = on; }
  event next_event() noexcept {
    if (count_ == 0)
      return {};
    const event first = events_[0];
    std::copy(events_.begin() + 1, events_.begin() + static_cast<std::ptrdiff_t>(count_),
              events_.begin());
    --count_;
    return first;
  }

  // For tests: what the host was told, and whether frames wake the program.
  [[nodiscard]] std::uint8_t address() const noexcept { return address_; }
  [[nodiscard]] bool watching() const noexcept { return watched_; }
  [[nodiscard]] bool is_open(std::uint8_t endpoint) noexcept { return of(endpoint).open; }
  // Whether something waits for next_event(): an interrupt.
  [[nodiscard]] bool interrupts() const noexcept { return count_ != 0; }

  // The wire's side (port).
  [[nodiscard]] bool attached() const noexcept override { return attached_; }
  void bus_reset(bool on) noexcept override {
    if (!on)
      return;
    // What the host had before it is told before it.
    const std::array<event, 64> earlier = events_;
    const std::size_t many = count_;
    clear();
    for (const event& e : std::span(earlier).first(many))
      if ((e.what == happened::sent || e.what == happened::received) && (e.endpoint & 0x0f) != 0)
        tell(e);
    tell({.what = happened::reset});
  }
  void frame(std::uint16_t) noexcept override {
    quiet_ = 0;
    if (asleep_) {
      asleep_ = false;
      tell({.what = happened::awake});
    }
    if (watched_)
      tell({.what = happened::frame});
  }
  answer arrived(token what, std::uint8_t address, std::uint8_t endpoint,
                 payload& reply) noexcept override {
    quiet_ = 0;
    if (address != address_)
      return current_ = nullptr, answer::none;
    current_token_ = what;
    current_number_ = endpoint & 0x0f;
    current_ = &sides_[current_number_ + (what == token::in ? 16u : 0u)];
    if (!current_->open)
      return current_ = nullptr, answer::none;
    if (what != token::in)
      return answer::ack;
    if (current_->stalled)
      return answer::stall;
    if (!current_->ready)
      return answer::nak;
    current_->going = true;
    reply = current_->packet;
    reply.data1 = current_->data1;
    return answer::data;
  }
  answer data(const payload& packet) noexcept override {
    if (current_ == nullptr)
      return answer::none;
    if (current_token_ == token::setup)
      return setup(packet);
    if (current_->stalled)
      return answer::stall;
    if (packet.data1 != current_->data1)
      return answer::ack; // the host did not hear the last ACK
    if (!current_->ready)
      return answer::nak;
    current_->packet = packet;
    received += current_number_ != 0 ? 1 : 0;
    current_->ready = false;
    current_->data1 = !current_->data1;
    tell({.what = happened::received,
          .endpoint = current_number_,
          .size = static_cast<std::uint8_t>(packet.size)});
    return answer::ack;
  }
  void answered(bool acknowledged) noexcept override {
    // Null, or not going, when the program closed the endpoint while the packet was on the wire.
    if (current_ == nullptr || !current_->going)
      return;
    current_->going = false;
    if (!acknowledged)
      return;
    current_->ready = false;
    current_->data1 = !current_->data1;
    if (current_number_ == 0 && next_address_ != address_)
      address_ = next_address_;
    tell({.what = happened::sent, .endpoint = static_cast<std::uint8_t>(0x80 | current_number_)});
  }
  void pass(std::uint64_t ticks) noexcept override {
    quiet_ += ticks;
    if (quiet_ >= 3 * ticks_per_ms && !asleep_ && met_) {
      asleep_ = true;
      tell({.what = happened::asleep});
    }
  }

private:
  // One direction of an endpoint.
  struct side {
    payload packet{};
    bool open = false, stalled = false;
    bool data1 = false; // the next packet's toggle
    bool ready = false; // a packet to send lies here, or one may come
    bool going = false; // and it is on the wire
  };

  side& of(std::uint8_t endpoint) noexcept {
    return sides_[(endpoint & 0x0fu) + ((endpoint & 0x80) != 0 ? 16u : 0u)];
  }
  // Whether a call for the control endpoint is for a request that a newer one, not told yet, has
  // ended.
  [[nodiscard]] bool overtaken(std::uint8_t endpoint) const noexcept {
    return (endpoint & 0x0f) == 0 &&
           std::ranges::any_of(std::span(events_).first(count_),
                               [](const event& e) { return e.what == happened::setup; });
  }
  void tell(const event& e) noexcept {
    if (count_ != 0 && e.what == happened::frame && events_[count_ - 1].what == happened::frame)
      return; // a flag, not a queue
    VTR_ASSERT(count_ < events_.size());
    events_[count_++] = e;
  }
  void forget(auto&& which) noexcept {
    const auto end = events_.begin() + static_cast<std::ptrdiff_t>(count_);
    count_ =
        static_cast<std::size_t>(std::remove_if(events_.begin(), end, which) - events_.begin());
  }
  void clear() noexcept {
    sides_ = {};
    sides_[0].open = sides_[16].open = true;
    count_ = 0;
    address_ = next_address_ = 0;
    watched_ = false;
    current_ = nullptr;
    asleep_ = false;
    met_ = attached_;
    quiet_ = 0;
  }
  answer setup(const payload& packet) noexcept {
    if (packet.size != 8)
      return answer::none;
    forget([](const event& e) {
      return e.what == happened::setup ||
             ((e.what == happened::sent || e.what == happened::received) &&
              (e.endpoint & 0x0f) == 0);
    });
    next_address_ = address_;
    for (const std::uint8_t endpoint : {std::uint8_t{0x00}, std::uint8_t{0x80}}) {
      of(endpoint).stalled = of(endpoint).ready = false;
      of(endpoint).data1 = true;
    }
    tell({.what = happened::setup,
          .doubtful = next_is_doubtful,
          .setup = usb::setup_packet::decode(packet.view().first<8>())});
    next_is_doubtful = false;
    return answer::ack;
  }

  std::array<side, 32> sides_{}; // 0 to 15 from the host, 16 to 31 to it
  std::array<event, 64> events_{};
  std::size_t count_ = 0;
  side* current_ = nullptr; // of the transaction that runs
  token current_token_ = token::in;
  std::uint8_t current_number_ = 0, address_ = 0, next_address_ = 0;
  std::uint64_t quiet_ = 0; // ticks since the host was heard
  bool attached_ = false, watched_ = false, asleep_ = false;
  bool met_ = false; // the bus was reset since connect()
};

} // namespace vtr::usb_device::testing
