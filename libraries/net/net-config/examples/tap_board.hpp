// Your PC in the part of a device, as net::machine takes it (net::board): the clock, the events,
// random numbers, and a network card whose cable ends in Linux, as the TAP device of that name. A
// device has another board; what runs on it stays the same.
#pragma once

#include <algorithm>
#include <csignal>
#include <cstring>
#include <net/if.h>
#include <optional>
#include <stdexcept>
#include <string>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/time/time.hpp>
#include <vtr/uring/tap.hpp>

// The card. `ip link set tap0 carrier off` pulls its cable out, and `carrier on` puts it back.
class tap_card : public vtr::uring::tap_device {
public:
  // Throws std::runtime_error, with the reason, when there is no such device, when it is not up,
  // and when Linux does not give it.
  tap_card(vtr::uring::ring& ring, const char* name)
      : tap_device(open_or_throw(ring, name)),
        asks_(::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)) {
    std::strncpy(device_.ifr_name, name, IFNAMSIZ - 1);
    // The program has just opened the device, and Linux takes a moment to call that a cable.
    for (int looks = 0; !in_ && looks < 100; ++looks) {
      in_ = look().value_or(false);
      ::usleep(in_ ? 0 : 10'000);
    }
  }
  tap_card(const tap_card&) = delete;
  tap_card& operator=(const tap_card&) = delete;
  ~tap_card() { ::close(asks_); }

  [[nodiscard]] bool link_up() const noexcept { return in_; }
  std::optional<bool> link_changed() noexcept {
    const std::optional<bool> now = look();
    there_ = now.has_value();
    if (!now || *now == in_)
      return std::nullopt;
    return in_ = *now;
  }
  [[nodiscard]] bool ready() const noexcept { return there_; } // false when somebody deletes it

private:
  static tap_device open_or_throw(vtr::uring::ring& ring, const char* name) {
    const std::string device(name);
    if (!is_up(name)) // Linux would make a missing one, and lose the first frame for good
      throw std::runtime_error(device + " is not there, or not up: ip link set " + device + " up");
    // The card's number. Another machine on the same network needs another one.
    auto opened = tap_device::open(ring, name, {{0x02, 0x00, 0x00, 0x00, 0x00, 0x03}});
    if (!opened)
      throw std::runtime_error("cannot open " + device +
                               ": another program has it, or you may not");
    return std::move(*opened);
  }
  static bool is_up(const char* device) {
    ifreq asked{};
    std::strncpy(asked.ifr_name, device, IFNAMSIZ - 1);
    const int asks = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    const bool there = ::ioctl(asks, SIOCGIFFLAGS, &asked) == 0;
    ::close(asks);
    return there && (asked.ifr_flags & IFF_UP) != 0;
  }
  std::optional<bool> look() noexcept {
    if (::ioctl(asks_, SIOCGIFFLAGS, &device_) != 0)
      return std::nullopt;
    return (device_.ifr_flags & IFF_RUNNING) != 0; // Linux says so within a second
  }
  int asks_;
  ifreq device_{};
  bool in_ = false, there_ = true;
};

class tap_board {
public:
  using card_type = tap_card;

  // Throws std::runtime_error where Linux gives no io_uring.
  explicit tap_board(const char* device) : device_(device) {
    if (!ring_.init())
      throw std::runtime_error("no io_uring here");
    for (const int signal : {SIGINT, SIGTERM})
      std::signal(signal, [](int) { pressed_ = 1; });
  }
  // Requested by Ctrl-C or `kill`: the switch of the device.
  [[nodiscard]] vtr::io::cancel_token off() noexcept { return off_.token(); }

  [[nodiscard]] vtr::exec::executor& loop() noexcept { return loop_; }
  [[nodiscard]] vtr::random::getrandom_source& entropy() noexcept { return entropy_; }
  tap_card make_card(vtr::buffer_pool& /*frames*/) { return tap_card(ring_, device_); }
  bool poll() noexcept {
    if (pressed_ != 0)
      off_.request_cancel();
    return ring_.poll();
  }
  void wait(vtr::time::instant deadline) noexcept { // and look at the switch now and then
    ring_.wait(std::min(deadline, loop_.now() + vtr::time::milliseconds(100)));
  }

private:
  static inline volatile std::sig_atomic_t pressed_ = 0;
  const char* device_;
  vtr::uring::ring ring_;
  vtr::uring::monotonic_clock clock_;
  vtr::exec::executor loop_{vtr::time::clock_ref(clock_)};
  vtr::random::getrandom_source entropy_;
  vtr::io::cancel_source off_;
};
