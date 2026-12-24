// What becomes of a machine's address when the server, the network or its neighbors make
// trouble. Each case runs in a network of its own, and prints when the address changes.
#include "small_server.hpp"

#include <array>
#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace dhcp = vtr::dhcp;
namespace io = vtr::io;

namespace {

double seconds(vtr::time::instant at) { return static_cast<double>(at.ns) * 1e-9; }

class telling_host : public vtr::net::dhcp_host_adapter {
public:
  telling_host(vtr::net::stack& machine, vtr::exec::executor& loop)
      : dhcp_host_adapter(machine), loop_(&loop) {}
  void bind(const dhcp::lease_info& lease) noexcept {
    dhcp_host_adapter::bind(lease);
    if (lease.address == last_) // a renewal
      return;
    last_ = lease.address;
    char address[16] = {};
    io::format(lease.address, address);
    std::printf("  %6.0f s: %s\n", seconds(loop_->now()), address);
  }
  void unbind() noexcept {
    dhcp_host_adapter::unbind();
    last_ = {};
    std::printf("  %6.0f s: no address\n", seconds(loop_->now()));
  }

private:
  vtr::exec::executor* loop_;
  io::ipv4_address last_{};
};

// An office with a server, and a machine that wants an address.
struct office {
  vtr::net::testing::sim_network net;
  small_server server;
  vtr::net::stack& server_host = net.add_host(1).net;
  vtr::net::stack& machine = net.add_host(2, false).net;
  vtr::fixed_buffer_pool<2048, 4> buffers;
  telling_host host{machine, net.ex};
  vtr::net::legacy::udp_socket socket =
      std::move(*vtr::net::legacy::udp_bind(machine, dhcp::client_port));
  dhcp::client<vtr::net::legacy::udp_socket, vtr::exec::executor, telling_host> client{
      socket, net.ex, host, machine.mac(), buffers, {.seed = vtr::random::key{1, 2}}};
  io::cancel_source stop, close;

  office() {
    vtr::net::report_address_loss(machine, client);
    net.ex.spawn(server.run(server_host, close.token()));
  }
  ~office() {
    close.request_cancel();
    (void)net.run_until([&] { return net.ex.stats().live_tasks == 0; });
  }
  auto sleep(int duration) { return net.ex.sleep_for(vtr::time::seconds(duration)); }
};

// Runs the client while `story` happens.
bool run(const char* what, vtr::task<void> (*story)(office&)) {
  std::printf("%s\n", what);
  office here;
  auto told = [](office& o, vtr::task<void> story_of) -> vtr::task<void> {
    co_await std::move(story_of);
    o.stop.request_cancel();
  };
  auto both = [](office& o, vtr::task<void> events) -> vtr::task<void> {
    co_await vtr::when_all(o.client.run(o.stop.token()), std::move(events));
  };
  return here.net.run(both(here, told(here, story(here))), vtr::time::seconds(100'000));
}

vtr::task<void> nobody_answers(office& here) {
  here.server.silent = true;
  co_await here.sleep(3600);
  std::printf("  asked %u times in an hour\n", here.server.discovers);
}

vtr::task<void> refused(office& here) {
  here.server.refuses = true;
  co_await here.sleep(3600);
  std::printf("  asked %u times in an hour\n", here.server.discovers);
}

vtr::task<void> taken(office& here) {
  here.net.add_host(50); // somebody typed this address in by hand
  co_await here.sleep(60);
}

vtr::task<void> server_dies(office& here) {
  co_await here.sleep(60);
  here.server.silent = true;
  std::printf("  %6.0f s: (the server dies)\n", seconds(here.net.ex.now()));
  co_await here.sleep(4000);
}

vtr::task<void> cable(office& here) {
  co_await here.sleep(60);
  here.client.link_changed(false);
  std::printf("  %6.0f s: (the cable is out)\n", seconds(here.net.ex.now()));
  co_await here.sleep(60);
  here.client.link_changed(true);
  std::printf("  %6.0f s: (it is in again)\n", seconds(here.net.ex.now()));
  const unsigned before = here.server.requests;
  co_await here.sleep(10);
  std::printf("  asked whether the address still holds: %s\n",
              here.server.requests > before ? "yes" : "no");
}

vtr::task<void> no_buffers(office& here) {
  std::array<vtr::lease, 4> others;
  for (vtr::lease& each : others)
    each = here.buffers.try_acquire();
  co_await here.sleep(60);
  std::printf("  %6.0f s: (the buffers are free again)\n", seconds(here.net.ex.now()));
  others = {};
  co_await here.sleep(120);
}

} // namespace

int main() {
  bool ran = run("no server answers", nobody_answers);
  ran &= run("the server refuses", refused);
  ran &= run("the address is taken", taken);
  ran &= run("the server dies", server_dies);
  ran &= run("the cable is pulled", cable);
  ran &= run("no buffer is free", no_buffers);
  return ran ? 0 : 1;
}
