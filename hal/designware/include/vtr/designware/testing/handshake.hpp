// A peripheral's DMA handshake as the register models raise it toward axi_dmac_model
// (ssi_model's dma_tx_req and dma_rx_req with their singles, i2s_model's). Not for images.
#pragma once

#include <cstdint>

namespace vtr::designware::testing {

// A handshake's request: none, a single item, or a burst (the engine's MSIZE items).
enum class dma_request : std::uint8_t { none, single, burst };

} // namespace vtr::designware::testing
