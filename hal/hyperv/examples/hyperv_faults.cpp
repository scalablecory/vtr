// The diary's virtual machine on seven hosts, six of which have something wrong with them.
#include "boot_diary.hpp"
#include "simulated_pc.hpp"

#include <cstdio>

namespace {

void say(std::int64_t, std::int64_t) { std::fputs("written", stdout); }

vtr::task<void> program(vm_devices& vm) {
  const auto start = vm.loop.now();
  try {
    if (const char* problem = co_await write_diary(vm, {.lun = 1}, &say); problem != nullptr)
      std::fputs(problem, stdout);
  } catch (const vtr::failure& failed) {
    std::printf("the host keeps our memory: %s", failed.what());
  }
  std::printf(", after %d s\n", static_cast<int>((vm.loop.now() - start).ns / 1'000'000'000));
}

void on(const char* name, simulated_pc& pc) {
  std::printf("%-16s", name);
  pc.run(program);
}

} // namespace

int main() {
  // guide: hosts
  simulated_pc good("switched"), other("somebody"), bare("switched"), mute("switched"),
      empty("switched"), worn("switched"), stuck("switched");
  bare.host.absent = true;        // a hypervisor without the bus
  mute.time.silent = true;        // a time service that says nothing
  empty.controller.detach(1);     // no disk at unit 1
  worn.disk.refuses_flush = true; // a disk that cannot keep what it is told
  stuck.controller.mute = {7};    // a controller that does not answer our first question
  // guide: end
  on("good:", good);
  on("another's disk:", other);
  on("no bus:", bare);
  on("no time:", mute);
  on("no disk:", empty);
  on("worn disk:", worn);
  on("stuck:", stuck);
}
