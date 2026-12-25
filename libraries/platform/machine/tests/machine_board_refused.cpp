// Compile-fail tests (machine_board_refused_*): case 0, a board with every part, must compile, and
// each other case must fail with the sentence that CMakeLists.txt names for it.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/machine/board_check.hpp>

namespace machine = vtr::machine;

struct whole {
  struct dma_memory {
    static constexpr bool coherent = true;
    static vtr::phys_addr phys_of(const void*) noexcept { return {}; }
    static void clean(std::span<const std::byte>) noexcept {}
    static void invalidate(std::span<const std::byte>) noexcept {}
  };
  struct console {
    void write(std::string_view) {}
  };
  struct mmio_mapper {
    volatile void* operator()(vtr::phys_addr, std::uint64_t) { return nullptr; }
  };
};
struct empty {};
struct wrong {
  struct dma_memory {
    static constexpr bool coherent = true;
    static std::uint64_t phys_of(const void*) noexcept { return 0; } // no phys_addr
    static void clean(std::span<const std::byte>) noexcept {}
    static void invalidate(std::span<const std::byte>) noexcept {}
  };
  struct console {
    void print(std::string_view) {}
  };
  struct mmio_mapper {
    int operator()(vtr::phys_addr, std::uint64_t) { return 0; }
  };
};

#if VTR_CASE == 0
static_assert(
    machine::board_check<whole, machine::has_dma, machine::has_console, machine::has_mmio>);
static_assert(machine::board_check<empty>); // nothing is asked of it
#elif VTR_CASE == 1
static_assert(machine::board_check<empty, machine::has_dma>);
#elif VTR_CASE == 2
static_assert(machine::board_check<wrong, machine::has_dma>);
#elif VTR_CASE == 3
static_assert(machine::board_check<empty, machine::has_console>);
#elif VTR_CASE == 4
static_assert(machine::board_check<wrong, machine::has_console>);
#elif VTR_CASE == 5
static_assert(machine::board_check<empty, machine::has_mmio>);
#elif VTR_CASE == 6
static_assert(machine::board_check<wrong, machine::has_mmio>);
#endif
