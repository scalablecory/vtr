// Internal to platforms/aarch64-kernel: what entry.cpp asks of board.cpp.
#pragma once

#include <optional>
#include <vtr/platform/platform.hpp>

namespace vtr::platform::detail {
boot_info& boot_state() noexcept;
// The console the tree names, set up and mapped (in the tables setup switches to).
void console_setup() noexcept;
// The machine description for hal/aarch64's setup: the PL011, the GIC or the board's own
// interrupt handler, PSCI.
aarch64::machine_description machine_for(const board::description& d) noexcept;
// After setup: the BCM2836/BCM2835 controllers, the PM block.
void board_setup() noexcept;
// Before the console exists: ends the run with a failed status (semihosting), else parks.
[[noreturn]] void early_failure() noexcept;
} // namespace vtr::platform::detail
