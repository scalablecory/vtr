// A machine on a network that Linux makes: a TAP device, whose one end is Linux's and whose other
// end is this program's, with a network card and a network stack of its own. In an image, your
// board's card and clock are in its place.
// Mirrored in libraries/net/linklocal/examples/tap_machine.hpp: change both.
#pragma once

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vtr/exec/run.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/tap.hpp>

class tap_machine {
  vtr::uring::ring ring_;
  vtr::uring::monotonic_clock clock_;
  vtr::paged_buffer_pool<> buffers_{2048};

public:
  vtr::exec::executor loop{vtr::time::clock_ref(clock_)};
  vtr::uring::tap_device card;
  vtr::net::protocol_stack<vtr::net::stack_protocols{.tcp = false}> net;

  // `mac` is the card's number, and `address` the machine's, if it has one from the start. Ends
  // the program when Linux gives no such device.
  tap_machine(const char* device, vtr::io::mac_address mac, vtr::ip::interface_config address = {})
      : card(open(ring_, device, mac)),
        net({.secret = secret(), .mac = mac, .ip = address}, {.connections = 0, .listeners = 0},
            vtr::time::clock_ref(clock_), buffers_, {}) {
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
    const int status = vtr::exec::run(loop, std::move(program), ring_, net);
    over.request_cancel();
    vtr::exec::drain(loop, ring_, net);
    return status;
  }

private:
  static vtr::uring::tap_device open(vtr::uring::ring& ring, const char* name,
                                     vtr::io::mac_address mac) {
    if (!ring.init()) {
      std::puts("no io_uring here");
      std::exit(1);
    }
    auto device = vtr::uring::tap_device::open(ring, name, mac);
    if (!device) {
      std::printf("cannot open %s\n", name);
      std::exit(1);
    }
    return std::move(*device);
  }

  vtr::task<void> watch_keyboard(vtr::io::cancel_source& stop, vtr::io::cancel_token over) {
    while (pressed_ == 0)
      if (!co_await loop.sleep_for(vtr::time::milliseconds(100), over))
        co_return;
    stop.request_cancel();
  }
  static inline volatile std::sig_atomic_t pressed_ = 0; // Ctrl-C, or `kill`
};
