// A disk driver on a board where the disk does not see the processor's cache and counts
// addresses its own way; the board is a model, so that the driver's mistakes show on a PC.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <print>
#include <span>
#include <string_view>
#include <vtr/buffer/lease.hpp>
#include <vtr/machine/dma_lines.hpp>
#include <vtr/machine/machine.hpp>

namespace machine = vtr::machine;

namespace {
// guide: board
// 8 KiB of memory at 0x80000000, twice: as the processor sees it through its cache, and as it
// is in the chips. Only clean and invalidate make the two agree, one line of 64 bytes at a time.
struct board {
  alignas(64) static inline std::array<std::byte, 8192> cache, chips;

  static constexpr bool coherent = false;
  static vtr::phys_addr phys_of(const void* p) noexcept {
    const auto offset = static_cast<const std::byte*>(p) - cache.data();
    return vtr::phys_addr{0x8000'0000 + static_cast<std::uint64_t>(offset)};
  }
  static void clean(std::span<const std::byte> s) noexcept { copy_lines(s, cache, chips); }
  static void invalidate(std::span<const std::byte> s) noexcept { copy_lines(s, chips, cache); }

private:
  static void copy_lines(std::span<const std::byte> s, const auto& from, auto& to) noexcept {
    const auto start = static_cast<std::size_t>(s.data() - cache.data());
    for (std::size_t at = start / 64 * 64; at < start + s.size(); at += 64)
      std::memcpy(&to[at], &from[at], 64);
  }
};
// guide: end

// The disk: it writes a sector to an address of its bus, where the memory is at 0xc0000000.
struct disk {
  void read(vtr::dma_addr to) {
    std::memcpy(&board::chips[to.value - 0xc000'0000], sector.data(), sector.size());
  }
  // The other way: it keeps what it finds in memory there.
  void write(vtr::dma_addr from) {
    std::memcpy(sector.data(), &board::chips[from.value - 0xc000'0000], sector.size());
  }
  std::array<char, 8> sector = {'s', 'e', 'c', 't', 'o', 'r', ' ', '7'};
};

// guide: driver
// Reads a sector into an empty buffer. Null, or why not.
template <machine::dma_domain Memory>
const char* read_sector(disk& device, Memory& memory, vtr::lease& buffer) {
  if (buffer.size() != 0 || buffer.tailroom() < 512)
    return "not empty, or too small";
  if (!machine::owns_dma_lines<Memory>(buffer, 0, buffer.tailroom())) // all that map covers
    return "shares a cache line with other data";
  const auto direction = machine::dma_direction::from_device;
  const auto address = memory.map(buffer, direction);
  if (!address)
    return "out of the disk's reach";
  device.read(*address);
  memory.unmap(buffer, direction);
  buffer.commit(512);
  return nullptr;
}

// Writes the first sector of the buffer. The device changes nothing there, so it may share lines.
template <machine::dma_domain Memory>
bool write_sector(disk& device, Memory& memory, const vtr::lease& buffer) {
  if (buffer.size() < 512)
    return false;
  const auto address = memory.map(buffer, machine::dma_direction::to_device);
  if (!address)
    return false;
  device.write(*address);
  memory.unmap(buffer, machine::dma_direction::to_device);
  return true;
}
// guide: end

std::string_view text(std::span<const std::byte> bytes) {
  return {reinterpret_cast<const char*>(bytes.data()), 8};
}
} // namespace

int main() {
  std::ranges::fill(board::cache, std::byte{'-'});
  std::ranges::fill(board::chips, std::byte{'-'});
  disk device;

  // guide: use
  // The disk reaches the first 4 KiB of the memory, and calls them 0xc0000000.
  machine::linear_dma_domain<board> memory(
      {vtr::phys_addr{0x8000'0000}, vtr::dma_addr{0xc000'0000}, 4096});

  const auto try_at = [&](std::size_t offset) {
    auto buffer = vtr::lease::borrow(std::span(board::cache).subspan(offset, 512));
    const char* problem = read_sector(device, memory, buffer);
    std::println("buffer at {}: {}", offset, problem ? problem : text(buffer.bytes()));
  };
  try_at(1024);
  try_at(1032);
  try_at(4096);

  // The driver that nobody should write: the right address, and no map and unmap.
  device.read(vtr::dma_addr{0xc000'0000 + 2048});
  std::println("by hand at 2048: {}", text(std::span(board::cache).subspan(2048)));

  auto buffer = vtr::lease::borrow(std::span(board::cache).subspan(1024, 512));
  std::ranges::fill(buffer.append(512), std::byte{'x'});
  if (write_sector(device, memory, buffer))
    std::println("on the disk: {}", std::string_view(device.sector));
  // guide: end
}
