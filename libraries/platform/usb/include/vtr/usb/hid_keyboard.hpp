// A USB keyboard in the HID boot protocol (Device Class Definition for HID 1.11, appendix B
// and F; HID Usage Tables 1.4, chapter 10), over any host_controller.
//
// find_keyboard() reads a configuration for an interface of class HID, subclass boot,
// protocol keyboard, with an interrupt IN endpoint. start() sets the configuration, the
// boot protocol (SET_PROTOCOL 0: the 8-byte report of appendix B.1, whatever the report
// descriptor says) and an idle rate of 0 (reports only on change); a device that stalls
// SET_IDLE is used as it is (counted, HID 7.2.4 makes it optional for a keyboard in boot
// mode only in practice).
//
// run() reads the interrupt endpoint every `poll_period` (the endpoint's bInterval, at
// least 1 ms) and turns each report into key events: a usage in the new report and not the
// old one is a press, the reverse a release; modifier bits are events of usages E0 to E7.
// What the device sends is untrusted: a report shorter than 8 bytes, and the phantom
// state (every key slot ErrorRollOver, usage 1), are dropped and counted, leaving the
// previous state. Events wait in a ring of `Events`; when it is full the newest event is
// dropped and counted. next() takes the oldest.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/usb.hpp>

namespace vtr::usb::hid {

inline constexpr std::uint8_t class_hid = 0x03, subclass_boot = 0x01, protocol_keyboard = 0x01;
inline constexpr std::uint8_t request_set_idle = 0x0a, request_set_protocol = 0x0b;
inline constexpr std::uint8_t usage_error_rollover = 0x01, usage_left_control = 0xe0;

struct keyboard_function {
  std::uint8_t configuration = 0;
  std::uint8_t interface = 0;
  endpoint_descriptor in{};
};

// The first boot keyboard interface (alternate 0) with an interrupt IN endpoint.
constexpr std::optional<keyboard_function>
find_keyboard(std::span<const std::byte> config) noexcept {
  const auto head = parse_configuration_header(config);
  if (!head || head->total_length > config.size())
    return std::nullopt;
  config = config.first(head->total_length);
  keyboard_function f;
  f.configuration = head->value;
  descriptor_walker w(config);
  bool in_kbd = false;
  while (const auto v = w.next()) {
    if (const auto i = parse_interface(*v)) {
      in_kbd = i->interface_class == class_hid && i->interface_subclass == subclass_boot &&
               i->interface_protocol == protocol_keyboard && i->alternate == 0;
      f.interface = i->number;
      continue;
    }
    if (!in_kbd)
      continue;
    if (const auto e = parse_endpoint(*v); e && e->type == transfer_type::interrupt &&
                                           e->dir() == direction::in && e->max_packet >= 8) {
      if (w.malformed())
        return std::nullopt;
      f.in = *e;
      return f;
    }
  }
  return std::nullopt;
}

// The boot keyboard report (appendix B.1): modifier bits, a reserved byte, six key usages.
struct report {
  std::uint8_t modifiers = 0;
  std::array<std::uint8_t, 6> keys{};
  [[nodiscard]] bool holds(std::uint8_t usage) const noexcept {
    for (auto k : keys)
      if (k == usage)
        return true;
    return false;
  }
};
// Nothing for fewer than 8 bytes or the phantom state (ErrorRollOver in every slot).
constexpr std::optional<report> parse_report(std::span<const std::byte> s) noexcept {
  if (s.size() < 8)
    return std::nullopt;
  report r;
  r.modifiers = std::to_integer<std::uint8_t>(s[0]);
  bool phantom = true;
  for (std::size_t i = 0; i < 6; ++i) {
    r.keys[i] = std::to_integer<std::uint8_t>(s[2 + i]);
    phantom &= r.keys[i] == usage_error_rollover;
  }
  if (phantom)
    return std::nullopt;
  return r;
}

// The character a usage types on a US layout with these modifiers (shift: bits 1 and 5),
// or 0 for a key that types none.
constexpr char to_ascii(std::uint8_t usage, std::uint8_t modifiers) noexcept {
  const bool shift = (modifiers & 0x22) != 0;
  if (usage >= 0x04 && usage <= 0x1d) // a to z
    return static_cast<char>((shift ? 'A' : 'a') + (usage - 0x04));
  if (usage >= 0x1e && usage <= 0x27) { // 1 to 9, 0
    constexpr char plain[] = "1234567890", shifted[] = "!@#$%^&*()";
    return (shift ? shifted : plain)[usage - 0x1e];
  }
  switch (usage) {
  case 0x28:
    return '\n';
  case 0x29:
    return '\x1b';
  case 0x2a:
    return '\b';
  case 0x2b:
    return '\t';
  case 0x2c:
    return ' ';
  default:
    break;
  }
  if (usage >= 0x2d && usage <= 0x38) { // - = [ ] \ (non-US #) ; ' ` , . /
    constexpr char plain[] = "-=[]\\#;'`,./", shifted[] = "_+{}|~:\"~<>?";
    return (shift ? shifted : plain)[usage - 0x2d];
  }
  return 0;
}

struct key_event {
  std::uint8_t usage = 0;
  bool pressed = false;
  std::uint8_t modifiers = 0; // after this event
  char ascii = 0;             // what a press types (0 for releases and non-typing keys)
};

struct keyboard_stats {
  std::uint64_t reports = 0;
  std::uint64_t bad_reports = 0; // shorter than 8 bytes
  std::uint64_t phantom = 0;     // ErrorRollOver in every slot
  std::uint64_t events = 0;
  std::uint64_t events_dropped = 0; // the ring was full
  std::uint64_t read_errors = 0;    // interrupt reads that failed (not NAKs)
  std::uint64_t idle_refused = 0;   // SET_IDLE stalled
  std::uint64_t timer_failures = 0;
};

template <host_controller H, io::timer_service T, std::size_t Events = 32>
class keyboard {
  static_assert(Events >= 1);

public:
  keyboard(H& h, T& timers) noexcept : h_(&h), timers_(&timers) {}
  keyboard(const keyboard&) = delete;
  keyboard& operator=(const keyboard&) = delete;

  // Brings up function `f` of enumerated device `d` (both stay where they are while the
  // keyboard runs). `scratch`: the requests' (no data stages), returned when done.
  // Errors: the requests' (host.hpp); SET_PROTOCOL must be taken.
  task<io::result<void>> start(device& d, const keyboard_function& f, vtr::lease scratch,
                               io::cancel_token stop) {
    if (scratch.empty())
      co_return std::unexpected(io::error::invalid_argument);
    scratch.clear();
    auto c = co_await control(*h_, *timers_, d.ep0, set_configuration(f.configuration),
                              std::move(scratch), stop);
    scratch = std::move(c.buffer);
    if (!c.status)
      co_return std::unexpected(c.status.error());
    scratch.clear();
    const setup_packet protocol{request_type::class_ | request_type::to_interface,
                                request_set_protocol, 0, f.interface, 0};
    c = co_await control(*h_, *timers_, d.ep0, protocol, std::move(scratch), stop);
    scratch = std::move(c.buffer);
    if (!c.status)
      co_return std::unexpected(c.status.error());
    scratch.clear();
    const setup_packet idle{request_type::class_ | request_type::to_interface, request_set_idle, 0,
                            f.interface, 0};
    c = co_await control(*h_, *timers_, d.ep0, idle, std::move(scratch), stop);
    if (!c.status) {
      if (c.status.error() != io::error::unsupported)
        co_return std::unexpected(c.status.error());
      ++stats_.idle_refused;
    }
    in_ = endpoint_pipe(d.address, f.in, d.speed);
    poll_period = time::milliseconds(f.in.interval == 0 ? 1 : f.in.interval);
    ready_ = true;
    co_return io::result<void>{};
  }

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  [[nodiscard]] const keyboard_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] const report& state() const noexcept { return last_; }
  [[nodiscard]] std::size_t pending() const noexcept { return count_; }

  // The oldest event not yet taken.
  std::optional<key_event> next() noexcept {
    if (count_ == 0)
      return std::nullopt;
    const key_event e = ring_[head_];
    head_ = (head_ + 1) % Events;
    --count_;
    return e;
  }

  // Reads reports until `stop`.
  task<void> run(io::cancel_token stop) {
    if (!ready_)
      co_return;
    while (!stop.requested()) {
      // One packet per read: a report fills a packet, so a longer request would run on
      // into the next report.
      const std::size_t n = in_.max_packet < 64 ? in_.max_packet : 64;
      auto c = co_await submit(*h_, in_, vtr::lease::borrow(std::span(buf_.bytes).first(n)), stop);
      if (c.status) {
        take(c.buffer.bytes());
      } else if (c.status.error() == io::error::canceled || c.status.error() == io::error::closed) {
        break;
      } else if (c.status.error() != io::error::timed_out) {
        ++stats_.read_errors;
      }
      // Every read waits the period: a failing endpoint is not a spin.
      if (!co_await io::pause_until(*timers_, timers_->now() + poll_period, stop))
        ++stats_.timer_failures;
    }
  }
  time::duration poll_period = time::milliseconds(10);

private:
  void take(std::span<const std::byte> b) noexcept {
    if (b.size() < 8) {
      ++stats_.bad_reports;
      return;
    }
    const auto r = parse_report(b);
    if (!r) {
      ++stats_.phantom;
      return;
    }
    ++stats_.reports;
    // Modifiers first (a shift pressed with a letter in one report applies to it).
    for (std::uint8_t bit = 0; bit < 8; ++bit) {
      const bool was = (last_.modifiers >> bit) & 1, now = (r->modifiers >> bit) & 1;
      if (was != now)
        push({static_cast<std::uint8_t>(usage_left_control + bit), now, r->modifiers, 0});
    }
    for (auto k : last_.keys)
      if (k > usage_error_rollover + 2 && !r->holds(k))
        push({k, false, r->modifiers, 0});
    for (auto k : r->keys)
      if (k > usage_error_rollover + 2 && !last_.holds(k))
        push({k, true, r->modifiers, to_ascii(k, r->modifiers)});
    last_ = *r;
  }
  void push(const key_event& e) noexcept {
    if (count_ == Events) {
      ++stats_.events_dropped;
      return;
    }
    ring_[(head_ + count_) % Events] = e;
    ++count_;
    ++stats_.events;
  }

  H* h_;
  T* timers_;
  pipe in_{};
  static_storage<64, 8> buf_{};
  report last_{};
  std::array<key_event, Events> ring_{};
  std::size_t head_ = 0, count_ = 0;
  keyboard_stats stats_{};
  bool ready_ = false;
};

} // namespace vtr::usb::hid
