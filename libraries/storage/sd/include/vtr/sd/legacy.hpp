// An SD card in the old form, for a caller not yet converted to decision 0096 (a FAT volume
// over the card, until 13j's E9): every failure a code in the completion again
// (io::legacy_block_device, vtr/io/legacy.hpp). Built as card is, over its controller and
// timers; converted() gives the converted card, for the block contract.
#pragma once

#include <vtr/io/legacy.hpp>
#include <vtr/sd/card.hpp>

namespace vtr::sd::legacy {

template <host_controller H, io::timer_service T>
using card = io::legacy_block_device<sd::card<H, T>>;

} // namespace vtr::sd::legacy
