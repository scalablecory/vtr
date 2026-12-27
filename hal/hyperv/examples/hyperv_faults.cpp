// The diary's virtual machine on eight hosts, seven of which have something wrong with them.
#include "boot_diary.hpp"
#include "simulated_pc.hpp"

#include <cstdio>

namespace {

void say(std::int64_t, std::int64_t) {}

void on(const char* name, simulated_pc& pc) {
  const auto start = pc.clock.now();
  std::printf("%-16s", name);
  // guide: catch
  try {
    hv::testing::machine vm(pc.host);
    hv::storvsc controller(vm);
    const bool ours = vm.run(write_diary(vm, controller, {.lun = 1}, &say), controller);
    std::fputs(ours ? "written" : "the disk is somebody else's", stdout);
  } catch (const vtr::failure& failed) {
    std::fputs(failed.what(), stdout);
  }
  // guide: end
  std::printf(", after %d s\n", static_cast<int>((pc.clock.now() - start).ns / 1'000'000'000));
}

} // namespace

int main() {
  // guide: hosts
  simulated_pc good("switched"), other("somebody"), bare("switched"), mute("switched"),
      empty("switched"), worn("switched"), stuck("switched"), dead("switched");
  bare.host.absent = true;        // a hypervisor without the bus
  mute.time.silent = true;        // a time service that says nothing
  empty.controller.detach(1);     // no disk at unit 1
  worn.disk.refuses_flush = true; // a disk that cannot keep what it is told
  stuck.controller.mute = {7};    // a controller that does not answer our first question
  dead.controller.mute = {7};     // the same, and a host that does not let the machine go either
  dead.host.mute = {hv::channel_message_type::unload};
  // guide: end
  on("good:", good);
  on("another's disk:", other);
  on("no bus:", bare);
  on("no time:", mute);
  on("no disk:", empty);
  on("worn disk:", worn);
  on("stuck:", stuck);
  on("dead:", dead);
}
