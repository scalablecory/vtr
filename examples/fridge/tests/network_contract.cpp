// The contract of net::network (vtr/net/testing/network_contract.hpp) on net::machine in an image,
// with the network card and the address that the PC gives it (ctest fridge_network_contract_qemu).
#include "../pc_board.hpp"

#include <vtr/exec/event_loop.hpp>
#include <vtr/net/testing/network_contract.hpp>
#include <vtr/net_config/machine.hpp>

using namespace vtr;

namespace {

using machine_type = net::machine<pc_board<e1000::e1000e_chip>::card_type>;

// One start and one end for all cases, as each of them takes some seconds.
struct fixture {
  machine_type& net;
  auto& network() noexcept { return net; }
  io::ipv6_address own_address() noexcept { return *net.own_address(); }
  std::uint16_t closed_port() noexcept { return 7; }
  bool run(task<void> work) {
    work.handle().resume();
    const time::instant until = net.loop().now() + time::seconds(20);
    exec::event_loop(net.loop(), [&] { return work.done() || net.loop().now() >= until; }, net);
    return work.done();
  }
};

task<bool> has_both_addresses(machine_type& net) {
  for (int looks = 0; looks < 200; ++looks) {
    if (!net.ipv4().now().address.is_any() && !net.ipv6().now().address.is_any())
      co_return true;
    (void)co_await net.loop().sleep_for(time::milliseconds(100));
  }
  co_return false;
}

} // namespace

int platform::app_main() noexcept try {
  static pc_board<e1000::e1000e_chip> pc;
  static net::machine net(pc, {.hostname = "contract"});
  fixture on{net};
  net.start();
  auto ready = has_both_addresses(net);
  ready.handle().resume();
  exec::event_loop(net.loop(), [&] { return ready.done(); }, net);
  if (!ready.handle().promise().take()) {
    print("network contract: no address\n");
    return 1;
  }
  int held = 0;
  for (const char* name : net::testing::network_case_names) {
    const auto report = net::testing::run_network_case(on, name);
    if (!report.ok()) { // what it left behind would spoil the next
      print("network contract: %s: line %d: %s\n", name, report.line, report.expr);
      return 1;
    }
    ++held;
  }
  net.leave();
  exec::event_loop(net.loop(), [&] { return net.has_left(); }, net);
  print("network contract: %d cases hold, addresses given back: %s\n", held,
        net.own_address() ? "no" : "yes");
  return 0;
} catch (const failure& e) {
  print("network contract: %s\n", e.what());
  return 1;
}
