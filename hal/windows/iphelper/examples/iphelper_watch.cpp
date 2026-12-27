// Notices when the machine moves to another network: a server that tells its neighbours its
// address has to tell them the new one, and to ask other servers for names.
#include <cstdio>
#include <exception>
#include <utility>
#include <vector>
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
  std::printf("we are at %s\n", io::text(address).c_str());
}

void ask_names_of(const std::vector<io::ipv6_address>& servers) {
  std::printf("names are asked of %s\n", servers.empty() ? "nobody" : "the network's servers");
}

// guide: follow
struct follower {
  vtr::exec::executor& loop;
  iocp::doorbell bell;
  iphelper::interface_state home{};
  iphelper::name_settings names{};
  int looked = 0;

  // Announces this machine's address and takes its name servers, now and each time they have
  // changed, until `stop`.
  vtr::task<void> follow(io::cancel_token stop) {
    try {
      const iphelper::change_watch connections(bell);
      const iphelper::name_settings_watch name_servers(bell);
      while (co_await bell.wait(stop)) { // they ring at the start, too
        look();
        // One change of network is many calls. Let most of them come before the next look.
        (void)co_await loop.sleep_for(vtr::time::milliseconds(200), stop);
      }
    } catch (const std::exception& e) {
      std::printf("Windows does not let us watch: %s\n", e.what());
    }
  }

  void look() { // holds the loop, and all that it serves, for about 4 ms
    ++looked;
    try {
      const std::uint32_t index = iphelper::default_interface();
      const iphelper::interface_state now = iphelper::read_interface(index, {});
      // Most calls concern something else.
      if (looked == 1 || now.index != home.index || now.address != home.address)
        announce(now.address);
      home = now;
      iphelper::name_settings asked = iphelper::read_name_settings();
      if (looked == 1 || asked != names)
        ask_names_of(asked.servers);
      names = std::move(asked);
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
