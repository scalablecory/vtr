// A virtual machine that writes on its disk when it was switched on, switched on twice. The host
// here is a simulated one; in the virtual machine it is the real Hyper-V.
#include "boot_diary.hpp"
#include "simulated_pc.hpp"

#include <chrono>
#include <cstdio>
#include <format>
#include <string>

namespace {

std::string in_words(std::int64_t seconds) {
  return std::format("{:%F %T}", std::chrono::sys_seconds(std::chrono::seconds(seconds)));
}

void say(std::int64_t now, std::int64_t before) {
  std::printf("switched on at %s UTC, ", in_words(now).c_str());
  if (before == 0)
    std::puts("and never before");
  else
    std::printf("and before that at %s\n", in_words(before).c_str());
}

void switch_on(simulated_pc& pc) {
  hv::testing::machine vm(pc.host);
  hv::storvsc controller(vm);
  if (!vm.run(write_diary(vm, controller, {.lun = 1}, &say), controller))
    std::puts("the disk is somebody else's, left alone");
}

} // namespace

int main() {
  simulated_pc pc("switched"); // the word that makes the disk ours
  switch_on(pc);
  pc.clock.follow(pc.clock.now() + vtr::time::seconds(9 * 3600)); // nine hours later
  switch_on(pc);
}
