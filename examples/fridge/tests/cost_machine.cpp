// What a report takes on net::machine (cost.hpp).
#include "cost.hpp"

#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>

int vtr::platform::app_main() noexcept try {
  const unsigned before = pages_now();
  static measured_board pc;
  static net::machine net(pc, {.hostname = "fridge-3"});
  print("cost: the object is %u bytes\n", static_cast<unsigned>(sizeof(net)));
  net::run(net, [&](auto& on) {
    return weigh(on, pc, before, [&on] {
      const auto own = on.own_address();
      return own && own->is_v4_mapped() && !on.trouble();
    });
  });
  print("cost: done\n");
  return 0;
} catch (const failure& e) {
  print("%s\n", e.what());
  return 1;
}
