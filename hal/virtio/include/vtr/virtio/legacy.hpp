// virtio-blk in the old form, for a caller not yet converted to decision 0096 (a FAT
// volume over the disk, until 13j's E9): every failure a code in the completion again
// (io::legacy_block_device, vtr/io/legacy.hpp). Built and initialized as blk_device is;
// converted() gives the converted driver, for the block contract.
#pragma once

#include <cstddef>
#include <vtr/io/legacy.hpp>
#include <vtr/virtio/blk.hpp>

namespace vtr::virtio::legacy {

template <wide_config_transport T, machine::dma_domain Dma, std::size_t QueueDepth = 32>
using blk_device = io::legacy_block_device<virtio::blk_device<T, Dma, QueueDepth>>;

} // namespace vtr::virtio::legacy
