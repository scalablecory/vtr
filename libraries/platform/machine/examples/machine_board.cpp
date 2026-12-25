// What a new board supplies to its drivers, and how the compiler says what is still missing. This
// one is a PC whose serial port is the standard output.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vtr/machine/board_check.hpp>
#include <vtr/machine/console_on.hpp>
#include <vtr/machine/machine.hpp>

namespace machine = vtr::machine;

namespace {
struct standard_output {
  bool room() noexcept { return true; }
  void send(std::uint8_t byte) noexcept { std::putchar(byte); }
  std::uint64_t ticks() noexcept { return 0; } // it always has room: nobody waits
  std::uint64_t stall_ticks() noexcept { return 64; }
  void pause() noexcept {}
};

// guide: board
struct my_board {
  // Each address is mapped at itself, and the devices see the processor's cache.
  struct dma_memory {
    static constexpr bool coherent = true;
    static vtr::phys_addr phys_of(const void* p) noexcept {
      return vtr::phys_addr{reinterpret_cast<std::uintptr_t>(p)};
    }
    static void clean(std::span<const std::byte>) noexcept {}
    static void invalidate(std::span<const std::byte>) noexcept {}
  };
  using console = machine::console_on<standard_output>;
};
static_assert(machine::board_check<my_board, machine::has_dma, machine::has_console>);
// guide: end
} // namespace

int main() { my_board::console().write("the board is complete\n"); }
