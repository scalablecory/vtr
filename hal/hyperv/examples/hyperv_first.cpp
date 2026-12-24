// A virtual machine that writes on its disk when it was switched on, switched on twice. The host
// here is a simulated one; in the virtual machine it is the real Hyper-V.
#include "boot_diary.hpp"
#include "simulated_pc.hpp"

#include <chrono>
#include <cstdio>
#include <format>

namespace {

std::string in_words(std::int64_t seconds) {
  return std::format("{:%F %T}", std::chrono::sys_seconds(std::chrono::seconds(seconds)));
}

void say(std::int64_t now, std::int64_t before) {
  std::printf("switched on at %s UTC", in_words(now).c_str());
  if (before != 0)
    std::printf(", and before that at %s", in_words(before).c_str());
  std::puts("");
}

vtr::task<void> program(vm_devices& vm) {
  try {
    const char* problem = co_await write_diary(vm, {.lun = 1}, &say);
    if (problem != nullptr)
      std::printf("no diary: %s\n", problem);
  } catch (const vtr::failure& failed) {
    std::printf("no diary: %s\n", failed.what());
  }
}

} // namespace

int main() {
  simulated_pc pc("switched"); // the word that makes the disk ours
  pc.run(program);
  pc.clock.follow(pc.clock.now() + vtr::time::seconds(9 * 3600)); // nine hours later
  pc.run(program);
}
