// The board's clock (vtr::platform::clock) against the shared clock contract
// (vtr/io/testing/clock_contract.hpp), booted under QEMU on every no-OS profile: the TSC on
// x86-64, the Arm generic timer on AArch64 (UEFI and kernel), the machine timer on RV32 and
// the board timer on Cortex-M. The contract's time passes through the platform's idle
// source: each wait arms the machine's timer interrupt for the deadline and sleeps until it
// (or another interrupt) wakes the core, repeated until the clock reads the deadline, so a
// timer that never fires leaves the image to the QEMU test's timeout. Prints
// "clock contract ok" and the waits it took, or the contract's failure.
#include <vtr/io/testing/clock_contract.hpp>
#include <vtr/platform/platform.hpp>

int vtr::platform::app_main() noexcept {
  platform::clock clock;
  platform::idle_source idle;
  int waits = 0;
  bool stuck = false;
  const char* failure = io::testing::clock_contract(clock, [&](time::duration span) {
    const time::instant until = clock.now() + span;
    // Bounded: a clock that stops leaves the loop rather than the image hanging here.
    for (int i = 0; i < 100'000 && clock.now() < until; ++i) {
      idle.wait(until);
      ++waits;
    }
    stuck = clock.now() < until;
  });
  if (stuck)
    failure = "the clock did not reach a deadline the idle source waited for";
  if (failure != nullptr) {
    platform::print("clock contract FAILED: %s\n", failure);
    return 1;
  }
  platform::print("clock contract ok: %d idle waits\n", waits);
  return 0;
}
