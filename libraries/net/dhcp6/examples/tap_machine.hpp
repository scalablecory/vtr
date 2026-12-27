// A machine on a network that Linux makes: a TAP device, whose one end is Linux's and whose other
// end is this program's, with a network card and a network stack of its own. In an image, your
// board's card and clock are in its place.
// Mirrored in libraries/net/dhcp/examples/tap_machine.hpp, but for the stack: change both.
#pragma once

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <net/if.h>
#include <optional>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/tap.hpp>

// The machine's network cable, for vtr::io::link_change: `ip link set tap0 carrier off` pulls it
// out, and `carrier on` puts it back.
class tap_cable {
public:
  explicit tap_cable(const char* device) : asks_(::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)) {
    std::strncpy(device_.ifr_name, device, IFNAMSIZ - 1);
    // The program has just opened the device, and Linux takes a moment to call that a cable.
    for (int looks = 0; !in_ && looks < 100; ++looks) {
      in_ = look().value_or(false);
      ::usleep(in_ ? 0 : 10'000);
    }
  }
  tap_cable(const tap_cable&) = delete;
  tap_cable& operator=(const tap_cable&) = delete;
  ~tap_cable() { ::close(asks_); }

  std::optional<bool> link_changed() {
    const std::optional<bool> now = look();
    there_ = now.has_value();
    if (!now || *now == in_)
      return std::nullopt;
    return in_ = *now;
  }
  [[nodiscard]] bool ready() const { return there_; } // false when somebody deletes the device

private:
  std::optional<bool> look() {
    if (::ioctl(asks_, SIOCGIFFLAGS, &device_) != 0)
      return std::nullopt;
    return (device_.ifr_flags & IFF_RUNNING) != 0; // Linux says so within a second
  }
  int asks_;
  ifreq device_{};
  bool in_ = false, there_ = true;
};

class tap_machine {
  vtr::uring::ring ring_;
  vtr::uring::monotonic_clock clock_;
  vtr::paged_buffer_pool<> buffers_{2048};

public:
  vtr::exec::executor loop{vtr::time::clock_ref(clock_)};
  vtr::uring::tap_device card;
  tap_cable cable;
  vtr::net::protocol_stack<vtr::net::stack_protocols{.tcp = false, .ipv6 = true}> net;

  // `mac` is the card's number. The machine has the address that every one gives itself for its
  // neighbors alone, and room for three more. Ends the program with a reason when there is no
  // such device, when it is not up, and when Linux does not give it.
  tap_machine(const char* device, vtr::io::mac_address mac)
      : card(open(ring_, device, mac)), cable(device),
        net({.secret = secret(), .mac = mac},
            {.connections = 0, .listeners = 0, .ipv6_addresses = 4},
            {.stable_secret = secret(), .reassembly = buffers_}, vtr::time::clock_ref(clock_),
            buffers_, {}) {
    vtr::net::attach_device(net, card);
  }

  // From Linux's entropy: another one at each call.
  static vtr::random::key secret() {
    return vtr::random::make_key(vtr::random::getrandom_source{});
  }

  // Runs `program` to its end, and returns what it does: the exit status. Ctrl-C and `kill` cancel
  // `stop`, on which it should end.
  int run(vtr::task<int> program, vtr::io::cancel_source& stop) {
    for (const int signal : {SIGINT, SIGTERM})
      std::signal(signal, [](int) { pressed_ = 1; });
    vtr::io::cancel_source over;
    loop.spawn(vtr::net::receive_loop(net, card, buffers_, over.token()));
    loop.spawn(watch_keyboard(stop, over.token()));
    const int status = vtr::exec::run(loop, or_say_why(std::move(program)), ring_, net);
    over.request_cancel();
    vtr::exec::drain(loop, ring_, net);
    return status;
  }

private:
  // A failure that nobody caught, such as a device that somebody deleted, ends the program well.
  static vtr::task<int> or_say_why(vtr::task<int> program) {
    try {
      co_return co_await std::move(program);
    } catch (const vtr::failure& e) {
      std::printf("the machine stops: %s\n", e.what());
    }
    co_return 1;
  }

  static vtr::uring::tap_device open(vtr::uring::ring& ring, const char* name,
                                     vtr::io::mac_address mac) {
    if (!ring.init()) {
      std::puts("no io_uring here");
      std::exit(1);
    }
    if (!is_up(name)) { // Linux would make a missing one, and lose the first frame for good
      std::printf("%s is not there, or not up: ip link set %s up\n", name, name);
      std::exit(1);
    }
    auto device = vtr::uring::tap_device::open(ring, name, mac);
    if (!device) {
      std::printf("cannot open %s: another program has it, or you may not\n", name);
      std::exit(1);
    }
    return std::move(*device);
  }
  static bool is_up(const char* device) {
    ifreq asked{};
    std::strncpy(asked.ifr_name, device, IFNAMSIZ - 1);
    const int asks = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    const bool there = ::ioctl(asks, SIOCGIFFLAGS, &asked) == 0;
    ::close(asks);
    return there && (asked.ifr_flags & IFF_UP) != 0;
  }

  vtr::task<void> watch_keyboard(vtr::io::cancel_source& stop, vtr::io::cancel_token over) {
    while (pressed_ == 0)
      if (!co_await loop.sleep_for(vtr::time::milliseconds(100), over))
        co_return;
    stop.request_cancel();
  }
  static inline volatile std::sig_atomic_t pressed_ = 0; // Ctrl-C, or `kill`
};
