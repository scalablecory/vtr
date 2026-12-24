// Memory that is not coherent with the CPU's cache, for the DMA domains' cache maintenance
// (decision 0039). Not for images.
//
// It has the CPU's view (`cpu`, standing for its data cache, by 64-byte line), memory itself
// (`ram`) and each line as it was when it last agreed with memory (`snap`). A line whose CPU
// view differs from its snapshot is dirty. clean() writes dirty lines back; invalidate() (DC
// CIVAC: clean and invalidate) writes dirty lines back, then reloads the CPU's view from
// memory. A device reads and writes `ram` only, so a buffer the CPU wrote and nobody cleaned
// reaches it stale, and one the device wrote reads stale to a CPU that did not invalidate (or
// is overwritten by a dirty line written back over it).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace vtr::bcm2835::testing {

// `Size` bytes of memory: the program's buffers are in `cpu`, the device's view is `ram`.
template <std::size_t Size>
struct coherence_model {
  static constexpr std::size_t line = 64;
  alignas(64) std::array<std::byte, Size> cpu{};
  std::array<std::byte, Size> ram{}, snap{};
  std::uint64_t cleans = 0, invalidates = 0, written_back = 0;

  [[nodiscard]] std::uint64_t offset_of(const void* at) const noexcept {
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(at) -
                                      reinterpret_cast<std::uintptr_t>(cpu.data()));
  }
  void clean(std::span<const std::byte> bytes) noexcept {
    ++cleans;
    each_line(bytes, [&](std::size_t at) { write_back(at); });
  }
  void invalidate(std::span<const std::byte> bytes) noexcept {
    ++invalidates;
    each_line(bytes, [&](std::size_t at) {
      write_back(at);
      std::memcpy(&cpu[at], &ram[at], line);
      std::memcpy(&snap[at], &ram[at], line);
    });
  }
  // Everything in agreement (as after a full clean and invalidate).
  void sync() noexcept {
    ram = cpu;
    snap = cpu;
  }

private:
  template <class F>
  void each_line(std::span<const std::byte> bytes, F f) noexcept {
    const std::uint64_t first = offset_of(bytes.data());
    if (first >= Size || bytes.empty())
      return;
    std::uint64_t end = first + bytes.size();
    end = end > Size ? Size : end;
    for (std::uint64_t at = first & ~std::uint64_t{line - 1}; at < end; at += line)
      f(static_cast<std::size_t>(at));
  }
  void write_back(std::size_t at) noexcept {
    if (std::memcmp(&cpu[at], &snap[at], line) != 0) {
      std::memcpy(&ram[at], &cpu[at], line);
      std::memcpy(&snap[at], &cpu[at], line);
      ++written_back;
    }
  }
};

} // namespace vtr::bcm2835::testing
