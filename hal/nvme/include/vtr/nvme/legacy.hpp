// The NVMe driver in the old form, for a caller not yet converted to decision 0096 (a FAT
// volume over the namespace, until 13j's E9): every failure a code in the completion again
// (io::legacy_block_device, vtr/io/legacy.hpp). Built and initialized as device is;
// converted() gives the converted driver, for the block contract.
#pragma once

#include <cstddef>
#include <vtr/io/legacy.hpp>
#include <vtr/nvme/nvme.hpp>

namespace vtr::nvme::legacy {

template <registers R, machine::dma_domain Dma, std::size_t QueueDepth = 32>
using device = io::legacy_block_device<nvme::device<R, Dma, QueueDepth>>;

} // namespace vtr::nvme::legacy
