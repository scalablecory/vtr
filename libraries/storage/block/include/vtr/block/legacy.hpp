// The simulated block device in the old form, for a caller not yet converted to decision
// 0096 (fat, exfat, partition and their tests, until 13j's E9): every failure a code in
// the completion again (io::legacy_block_device, vtr/io/legacy.hpp). Built with
// memory_device's own constructor; its faults and statistics are reached as before, and
// converted() gives the converted device.
#pragma once

#include <cstddef>
#include <vtr/block/memory_device.hpp>
#include <vtr/io/legacy.hpp>

namespace vtr::block::legacy {

template <std::size_t QueueDepth = 8, std::size_t MaxPending = 64>
using memory_device = io::legacy_block_device<block::memory_device<QueueDepth, MaxPending>>;

} // namespace vtr::block::legacy
