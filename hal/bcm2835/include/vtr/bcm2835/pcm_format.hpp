// The BCM2835 PCM block's registers, and what an i2s::stream_config is in them (BCM2835 ARM
// Peripherals manual, 8.8). For pcm.hpp, which drives the block.
//
// A frame starts with the bit clock in which the frame sync becomes active, and the
// channels' positions count from there (8.3, Figure 8-3):
//   i2s              sync low for the first slot; data one clock after each edge
//   left_justified   sync high for the first slot; data at each edge
//   right_justified  sync high for the first slot; data at the end of each slot
//   dsp_a, dsp_b     sync high for one clock; data one clock after it, or with it
// A channel may run past the end of its frame ("channels can also straddle the frame
// boundary"), as I²S with no spare clocks in a slot does. In every format data changes on
// the bit clock's falling edge and is sampled on the rising one (CLKI 1).
#pragma once

#include <cstdint>
#include <vtr/i2s/i2s.hpp>

namespace vtr::bcm2835 {

namespace pcm_regs {
inline constexpr std::uint32_t cs = 0x00, fifo = 0x04, mode = 0x08, rxc = 0x0c, txc = 0x10,
                               dreq = 0x14, inten = 0x18, intstc = 0x1c, gray = 0x20;
// CS_A. SYNC reads as it was written two bit clocks ago.
inline constexpr std::uint32_t cs_en = 1u << 0, cs_rxon = 1u << 1, cs_txon = 1u << 2,
                               cs_txclr = 1u << 3, cs_rxclr = 1u << 4, cs_txsync = 1u << 13,
                               cs_rxsync = 1u << 14, cs_txerr = 1u << 15, cs_rxerr = 1u << 16,
                               cs_txd = 1u << 19, cs_rxd = 1u << 20, cs_txe = 1u << 21,
                               cs_sync = 1u << 24, cs_stby = 1u << 25;
// MODE_A: FSLEN 9:0, FLEN 19:10 (a frame of FLEN + 1 clocks).
inline constexpr std::uint32_t mode_flen_shift = 10, mode_fsi = 1u << 20, mode_fsm = 1u << 21,
                               mode_clki = 1u << 22, mode_clkm = 1u << 23, mode_ftxp = 1u << 24,
                               mode_frxp = 1u << 25;
// RXC_A and TXC_A: channel 1 in 31:16 and channel 2 in 15:0, each WEX 15, EN 14, POS 13:4,
// WID 3:0 (a width of WEX * 16 + WID + 8).
[[nodiscard]] constexpr std::uint32_t channel(std::uint32_t position, std::uint32_t bits) noexcept {
  const std::uint32_t width = bits - 8;
  return (width >> 4) << 15 | 1u << 14 | position << 4 | (width & 0xfu);
}
} // namespace pcm_regs

// A stream as the block is given it.
struct pcm_format {
  std::uint32_t mode = 0, channels = 0; // MODE_A; RXC_A and TXC_A, which are the same
  std::uint32_t frame_bits = 32;        // bit clocks a frame
  std::uint32_t frame_words = 1;        // FIFO words a frame
  bool packed = false;                  // a word holds both channels' 16-bit samples
};

// The registers for `cfg`, which i2s::check_config accepts and has at most two channels.
[[nodiscard]] constexpr pcm_format pcm_layout(const i2s::stream_config& cfg) noexcept {
  using namespace pcm_regs;
  const std::uint32_t slot = i2s::slot_bits(cfg), bits = cfg.sample_bits;
  const bool pulse = cfg.format == i2s::format::dsp_a || cfg.format == i2s::format::dsp_b;
  const std::uint32_t first = cfg.format == i2s::format::i2s || cfg.format == i2s::format::dsp_a
                                  ? 1u
                              : cfg.format == i2s::format::right_justified ? slot - bits
                                                                           : 0u;
  pcm_format out;
  out.frame_bits = cfg.channels * slot;
  // Narrower samples are not packed: 8.3 says that they are then truncated, not from which end.
  out.packed = cfg.channels == 2 && bits == 16;
  out.frame_words = out.packed ? 1u : cfg.channels;
  out.channels = channel(first, bits) << 16;
  if (cfg.channels == 2)
    out.channels |= channel(first + slot, bits);
  out.mode = (out.frame_bits - 1) << mode_flen_shift | (pulse ? 1u : slot) | mode_clki;
  if (cfg.format == i2s::format::i2s)
    out.mode |= mode_fsi;
  if (cfg.role == i2s::role::target)
    out.mode |= mode_clkm | mode_fsm;
  if (out.packed)
    out.mode |= mode_ftxp | mode_frxp;
  return out;
}

} // namespace vtr::bcm2835
