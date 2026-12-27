// The program of adapter_life.hpp in an image, on the real hypervisor.
#include "adapter_life.hpp"

#include <vtr/hyperv/machine.hpp>

// guide: life
// The machine's whole life. `restart` and `switch_off` are the board's and do not return: on
// platforms/x86_64-uefi, vtr::platform::reset() and vtr::platform::finish(0).
void machine_life(print_line print, void (*restart)(), void (*switch_off)()) {
  auto wish = hv::power_wish::off;
  try {
    hv::machine vm; // throws on another hypervisor, and says what is missing
    hv::kept_adapter card(vm);
    wish = vm.run(live(vm, card, print), card);
    if (const char* trouble = vm.trouble()) // as we left the host's bus
      print("%s\n", trouble);
  } catch (const vtr::failure& failed) {
    print("%s\n", failed.what()); // no machine, no bus or no memory: there is nothing to wait for
  }
  if (wish == hv::power_wish::restart)
    restart();
  switch_off();
}
// guide: end
