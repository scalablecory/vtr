// The card slot of the drives' probes (fat_drive_probe.cpp, exfat_drive_probe.cpp and
// any_drive_probe.cpp).
#pragma once

#include <cstdint>
#include <optional>
#include <vtr/block/memory_device.hpp>
#include <vtr/exec/executor.hpp>

namespace storage_probe {

// A slot that tells of its cards: changed() compiles over no other. It has a name outside its
// file, or GCC calls each member of a drive over it unused.
struct slot : vtr::block::memory_device<8, 64> {
  using memory_device::memory_device;
  std::optional<std::uint32_t> medium_sign() const noexcept { return sign; }
  vtr::exec::executor& timers() const noexcept { return *loop; }
  vtr::exec::executor* loop = nullptr;
  std::uint32_t sign = 0;
};

} // namespace storage_probe
