// A run without memory for a coroutine (guest.hpp): each frame that it asks for is refused in its
// turn, alone and with all that follow. Whatever is refused, run() ends in order: what leaves it
// has a name, and the machine leaves the bus.
#include <string>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/kept_adapter.hpp>
#include <vtr/hyperv/netvsc.hpp>
#include <vtr/hyperv/storvsc.hpp>
#include <vtr/hyperv/testing/machine.hpp>
#include <vtr/hyperv/testing/netvsp_model.hpp>
#include <vtr/hyperv/testing/storvsp_model.hpp>
#include <vtr/testing/testing.hpp>

namespace {

namespace hv = vtr::hyperv;
namespace sim = vtr::hyperv::testing;
using vtr::refused_frames::refuse_nth;
using vtr::time::seconds;

struct pc {
  sim::hypervisor hypervisor;
  sim::virtual_loop clock;
  sim::vmbus_host host{hypervisor, clock};
  sim::netvsp adapter{host};
  sim::storvsp controller{host};
  sim::scsi_disk disk;

  pc() {
    host.add(adapter.device);
    host.add(controller.device);
    controller.attach(disk, 0);
  }
};

vtr::task<int> use_both(hv::guest& vm, hv::storvsc& controller) {
  co_await controller.start(vm.first(hv::scsi_class));
  (void)co_await vm.loop().sleep_for(seconds(2));
  co_return 7;
}

} // namespace

TEST_CASE("guest memory: a frame refused anywhere in a run ends it in order") {
  for (const std::size_t count : {std::size_t{1}, refuse_nth::every_later}) {
    std::size_t turns = 0, failed = 0;
    for (std::size_t n = 1; n < 200; ++n) {
      pc pc;
      sim::machine vm(pc.host);
      hv::kept_adapter card(vm);
      hv::storvsc controller(vm);
      std::size_t refused = 0;
      int result = 0;
      bool named = false;
      {
        const refuse_nth refusal(n, count);
        try {
          result = vm.run(use_both(vm, controller), controller, card);
        } catch (const vtr::out_of_space&) {
          named = true;
        }
        refused = refusal.refused();
      }
      CHECK(named || result == 7);
      CHECK(!vm.bus().connected());
      CHECK(vm.trouble() == nullptr); // a refusal is not taken for a silent host
      for (const std::string& each : pc.host.violations)
        CHECK_EQ(each, std::string("no violation"));
      if (refused == 0)
        break;
      ++turns;
      failed += named ? 1 : 0;
      // With memory again, the same machine, card and controller go on.
      CHECK_EQ(vm.run(use_both(vm, controller), controller, card), 7);
      CHECK_EQ(vm.pages_out(), 0);
    }
    CHECK(turns > 15);
    CHECK(turns < 199);
    CHECK(failed > 5);
  }
}
