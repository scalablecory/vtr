// Notices when the machine moves to another network: a server that tells its neighbours its
// address has to tell them the new one.
#include <cstdio>
#include <exception>
#include <vtr/exec/event_loop.hpp>
#include <vtr/iocp/doorbell.hpp>
#include <vtr/iphelper/network.hpp>

namespace io = vtr::io;
namespace iocp = vtr::iocp;
namespace iphelper = vtr::iphelper;

namespace {

void announce(const io::ipv4_address& address) {
  if (address == io::ipv4_address{}) {
    std::puts("we have no address");
    return;
  }
  char text[32] = {};
  io::format(address, text);
  std::printf("we are at %s\n", text);
}

// guide: follow
struct follower {
  vtr::exec::executor& loop;
  iocp::doorbell bell;
  iphelper::interface_state home{};
  int looked = 0;

  // Announces this machine's address, now and each time it has changed, until `stop`.
  vtr::task<void> follow(io::cancel_token stop) {
    // Windows calls this from threads of its own.
    const iphelper::change_watch watch(
        [](void* bell) noexcept { static_cast<iocp::doorbell*>(bell)->ring(); }, &bell);
    for (;;) {
      const bool rang = co_await bell.wait(stop); // the watch rings at the start, too
      if (!rang)
        co_return;
      look();
      // One change of network is many calls. Let them all come before the next look.
      (void)co_await loop.sleep_for(vtr::time::milliseconds(200), stop);
    }
  }

  void look() {
    ++looked;
    try {
      const std::uint32_t index = iphelper::default_interface();
      const iphelper::interface_state now = iphelper::read_interface(index, {});
      if (now.address != home.address) // most calls are about something else
        announce(now.address);
      home = now;
    } catch (const std::exception& e) { // the next change is another chance
      std::printf("the network: %s\n", e.what());
    }
  }
};
// guide: end

// No program can change the network just to show this, so it rings where Windows would.
vtr::task<void> evening(follower& f, io::cancel_source& stop) {
  while (f.looked == 0)
    (void)co_await f.loop.sleep_for(vtr::time::milliseconds(1));
  f.bell.ring();
  while (f.looked == 1)
    (void)co_await f.loop.sleep_for(vtr::time::milliseconds(1));
  std::puts("a call from Windows, and nothing that concerns us");
  stop.request_cancel();
}

} // namespace

int main() {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  follower f{loop, iocp::doorbell::open(port)};
  io::cancel_source stop;
  loop.spawn(f.follow(stop.token()));
  vtr::exec::run(loop, evening(f, stop), port);
  vtr::exec::drain(loop, port);
}
