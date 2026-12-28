// A full-speed USB cable for tests, between a host that a test moves and a device: packets, the
// time that they take, and what can happen to them on the way (USB 2.0, chapters 7 and 8). Not for
// images.
//
// Time counts in periods of 48 MHz, four to a bit. It passes in pass() and nowhere else, and
// whoever computes calls it: a host that waits, and a simulated processor at each access to a
// register. So a packet can arrive between any two accesses.
//
// One transaction runs at a time: a token, then data one way, then a handshake the other way. The
// device is asked when the token's last bit has arrived, and told of each later step when it
// happens. A frame begins each millisecond while frames(true).
//
// What it does not have: the lines' levels, bit stuffing, checksums (a packet arrives as it was
// sent, or not at all), low speed, hubs, and isochronous transfers.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/time/time.hpp>

namespace vtr::usb_device::testing {

inline constexpr std::uint64_t ticks_per_us = 48, ticks_per_ms = 48'000;
inline constexpr std::size_t packet_room = 64;

// The first packet of a transaction (USB 2.0, table 8-1).
enum class token : std::uint8_t { out, in, setup };
// What a side answers. `none`: nothing within the time that the other one waits.
enum class answer : std::uint8_t { none, ack, nak, stall, data };

// The data of one packet.
struct payload {
  bool data1 = false;
  std::size_t size = 0;
  std::array<std::byte, packet_room> bytes{};

  [[nodiscard]] std::span<const std::byte> view() const noexcept {
    return std::span(bytes).first(size);
  }
  void set(std::span<const std::byte> from) noexcept {
    VTR_ASSERT(from.size() <= packet_room);
    size = from.size();
    std::copy(from.begin(), from.end(), bytes.begin());
  }
};

// The device's end of the cable: its controller, as the bits on the wire see it.
class port {
public:
  port() = default;
  port(const port&) = delete;
  port& operator=(const port&) = delete;

  // Whether D+ is pulled up: a host sees a device then.
  [[nodiscard]] virtual bool attached() const noexcept = 0;
  // The host holds both lines low, or lets go of them.
  virtual void bus_reset(bool on) noexcept = 0;
  // A frame has begun.
  virtual void frame(std::uint16_t number) noexcept = 0;
  // A token has arrived. For `in` the answer is none, nak, stall, or data with `reply` filled. For
  // the other two it is not looked at.
  virtual answer arrived(token what, std::uint8_t address, std::uint8_t endpoint,
                         payload& reply) noexcept = 0;
  // The data behind an out or setup token has arrived whole: none, ack, nak or stall.
  virtual answer data(const payload& packet) noexcept = 0;
  // The host has the device's data (its ACK came), or the device waited for that in vain.
  virtual void answered(bool acknowledged) noexcept = 0;
  // Time passes in the device.
  virtual void pass(std::uint64_t ticks) noexcept = 0;

protected:
  ~port() = default;
};

// What happens to one transaction on the way.
enum class mishap : std::uint8_t {
  none,
  token_lost,     // the device hears nothing
  data_damaged,   // the receiver of the data throws it away and is silent
  handshake_lost, // the last packet does not arrive
};

// What the host sends, and what becomes of it.
struct transaction {
  token what = token::in;
  std::uint8_t address = 0, endpoint = 0;
  payload data{}; // of the host, for out and setup
  mishap spoiled = mishap::none;
};
// What the host saw of it: for an in token `data`, nak, stall or none; else ack, nak, stall or
// none.
struct outcome {
  answer what = answer::none;
  payload data{};
};

// The cable (above), with the time.
class wire {
public:
  // The device outlives it.
  explicit wire(port& device) noexcept : device_(&device) {}
  wire(const wire&) = delete;
  wire& operator=(const wire&) = delete;

  [[nodiscard]] std::uint64_t now() const noexcept { return now_; }

  // Somebody whose program goes on with the wire's time (running_host.hpp).
  class rider {
  public:
    // The time for which it waits; `never` while it waits for no time.
    [[nodiscard]] virtual std::uint64_t wakes_at() const noexcept = 0;
    // Called whenever something happened, or that time has come.
    virtual void go_on_if_due() noexcept = 0;

  protected:
    ~rider() = default;
  };
  // One at most, or null. It outlives the wire's use, or takes itself away.
  void carry(rider* who) noexcept { rider_ = who; }

  // A cable that is pulled ends what runs, and nothing passes until it is put back.
  void plug(bool in) noexcept {
    plugged_ = in;
    if (!in)
      step_ = step::idle;
  }
  [[nodiscard]] bool sees_device() const noexcept { return plugged_ && device_->attached(); }

  // The host's side. A reset ends what runs.
  void reset(bool on) noexcept {
    step_ = step::idle;
    held_ = on;
    if (plugged_)
      device_->bus_reset(on);
  }
  // Whether the host sends a frame each millisecond; one that is asleep does not.
  void frames(bool on) noexcept {
    if (on && !frames_)
      next_frame_ = now_ + ticks_per_ms;
    frames_ = on;
  }
  // Begins it; busy() until it is over, then last().
  void begin(const transaction& next) noexcept {
    VTR_ASSERT(!busy() && !held_);
    current_ = next;
    last_ = {};
    step_ = step::token_ends;
    due_ = now_ + token_ticks;
  }
  [[nodiscard]] bool busy() const noexcept { return step_ != step::idle; }
  [[nodiscard]] const outcome& last() const noexcept { return last_; }
  // When something happens next by itself, for who passes over the time in which nothing does.
  // Frames alone do not count: `never`, when nobody waits for anything else.
  static constexpr std::uint64_t never = ~std::uint64_t{0};
  [[nodiscard]] std::uint64_t next_at() const noexcept {
    std::uint64_t at = busy() ? due_ : never;
    if (rider_ != nullptr)
      at = std::min(at, std::max(rider_->wakes_at(), now_));
    return at != never && frames_ && !held_ ? std::min(at, std::max(next_frame_, now_)) : at;
  }

  void pass(std::uint64_t ticks) noexcept {
    const std::uint64_t end = now_ + ticks;
    while (now_ < end) {
      std::uint64_t next = end;
      if (busy())
        next = std::min(next, due_);
      else if (frames_ && !held_)
        next = std::min(next, std::max(next_frame_, now_));
      if (rider_ != nullptr)
        next = std::min(next, std::max(rider_->wakes_at(), now_));
      const std::uint64_t passed = next - now_;
      now_ = next;
      device_->pass(passed);
      if (busy()) {
        if (now_ == due_)
          go_on();
      } else if (frames_ && !held_ && now_ >= next_frame_) {
        next_frame_ += ticks_per_ms * ((now_ - next_frame_) / ticks_per_ms + 1);
        number_ = (number_ + 1) & 0x7ff;
        if (plugged_)
          device_->frame(number_);
      }
      if (rider_ != nullptr)
        rider_->go_on_if_due();
    }
  }

  // How long a packet of so many bytes takes, with its SYNC, PID, CRC and end (8.4.4).
  static constexpr std::uint64_t data_ticks(std::size_t bytes) noexcept {
    return 4 * (8 + 8 + 8 * std::uint64_t{bytes} + 16 + 3);
  }
  static constexpr std::uint64_t token_ticks = 4 * 35, handshake_ticks = 4 * 19, turn_ticks = 4 * 4,
                                 give_up_ticks = 4 * 18;

private:
  enum class step : std::uint8_t {
    idle,
    token_ends,     // then the device answers, or the host sends its data
    host_data_ends, // then the device sends its handshake
    data_ends,      // the device's; then the host sends its handshake
    handshake_ends, // of the host, at the device
    over,           // the host has the answer, or has waited for it
  };

  void next(step what, std::uint64_t ticks) noexcept {
    step_ = what;
    due_ = now_ + ticks;
  }
  void silent() noexcept {
    last_.what = answer::none;
    next(step::over, give_up_ticks);
  }
  void go_on() noexcept {
    switch (step_) {
    case step::idle:
      return;
    case step::token_ends:
      return token_ended();
    case step::host_data_ends:
      if (!plugged_ || reply_lost_ || current_.spoiled == mishap::data_damaged)
        return silent();
      last_.what = device_->data(current_.data);
      if (last_.what == answer::none || current_.spoiled == mishap::handshake_lost)
        return silent();
      return next(step::over, turn_ticks + handshake_ticks);
    case step::data_ends:
      if (current_.spoiled == mishap::data_damaged) {
        device_->answered(false);
        last_ = {};
        return silent();
      }
      return next(step::handshake_ends, turn_ticks + handshake_ticks);
    case step::handshake_ends:
      device_->answered(current_.spoiled != mishap::handshake_lost);
      step_ = step::idle;
      return;
    case step::over:
      step_ = step::idle;
      return;
    }
  }
  void token_ended() noexcept {
    reply_lost_ = !sees_device() || current_.spoiled == mishap::token_lost;
    answer said = answer::none;
    if (!reply_lost_)
      said = device_->arrived(current_.what, current_.address, current_.endpoint, last_.data);
    if (current_.what != token::in)
      return next(step::host_data_ends, turn_ticks + data_ticks(current_.data.size));
    if (said == answer::none)
      return silent();
    last_.what = said;
    if (said == answer::data)
      return next(step::data_ends, turn_ticks + data_ticks(last_.data.size));
    next(step::over, turn_ticks + handshake_ticks);
  }

  port* device_;
  rider* rider_ = nullptr;
  std::uint64_t now_ = 0, due_ = 0, next_frame_ = 0;
  step step_ = step::idle;
  transaction current_{};
  outcome last_{};
  std::uint16_t number_ = 0;
  bool plugged_ = true, held_ = false, frames_ = false;
  bool reply_lost_ = false; // the device did not hear the token
};

// The wire's time as a clock (vtr/time/time.hpp). The wire outlives it.
class wire_clock {
public:
  explicit wire_clock(const wire& of) noexcept : wire_(&of) {}
  [[nodiscard]] time::instant now() const noexcept {
    return time::instant{} + time::nanoseconds(static_cast<std::int64_t>(wire_->now() * 125 / 6));
  }

private:
  const wire* wire_;
};

} // namespace vtr::usb_device::testing
