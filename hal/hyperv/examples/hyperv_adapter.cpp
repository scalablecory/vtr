// The program of adapter_life.hpp while somebody clicks in the settings of the virtual machine: the
// network adapter is taken away, another is added, and then the machine is told to restart. The
// host here is a simulated one.
#include "adapter_life.hpp"

#include <cstdarg>
#include <cstdio>
#include <vtr/hyperv/testing/machine.hpp>
#include <vtr/hyperv/testing/netvsp_model.hpp>
#include <vtr/hyperv/testing/shutdown_model.hpp>

namespace sim = hv::testing;

namespace {

void print(const char* format, ...) {
  std::va_list args;
  va_start(args, format);
  std::vprintf(format, args);
  va_end(args);
}

} // namespace

int main() {
  // guide: desk
  sim::hypervisor hypervisor;
  sim::virtual_loop clock;
  sim::vmbus_host host(hypervisor, clock);
  sim::netvsp first(host), second(host);
  second.mac[5] = 4;
  sim::shutdown_service power(host);
  host.add(first.device);
  host.add(power.device);

  const auto at = [&](int seconds, auto what) { clock.after(vtr::time::seconds(seconds), what); };
  at(1, [&] { first.arrive(sim::frame_bytes(60)); });
  at(2, [&] { host.rescind(first.device); }); // somebody removes the adapter
  at(9, [&] { host.add(second.device); });    // and adds another
  at(10, [&] { second.arrive(sim::frame_bytes(1514)); });
  at(20, [&] { power.ask(sim::shutdown_service::restart); }); // "Restart"

  sim::machine vm(host);
  hv::kept_adapter card(vm);
  const hv::power_wish wish = vm.run(live(vm, card, &print), card);
  std::puts(wish == hv::power_wish::restart ? "starting again" : "switching off");
  // guide: end
}
