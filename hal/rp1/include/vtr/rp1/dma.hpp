// RP1's DMA controller (RP1 Peripherals 2.3.1, Table 2: `dma` at 0x40188000, an AHB block,
// clk_dma): designware::axi_dmac (vtr/designware/axi_dmac.hpp, which holds the channels, the
// linked lists, the bounds and the generation checks) on a claimed block of the endpoint
// layer (rp1.hpp), reaching memory through RP1's SRAM.
//
// What it gives:
//   dma_block<W>            the controller on one claimed block, over an sram_domain:
//                           start(), claim(), route(), acknowledge()
//   sram_domain             a machine::dma_domain over BAR2's mapping: a span inside it is
//                           the engine's system_sram_base plus its offset
//   dreq                    the handshake numbers (unverified: Linux's dt-bindings rp1.h)
//   spi_dreq(id, tx), i2s_dreq(id, tx)   a block's handshake, or none
//   ssi_dma_for(spi, scratch)  an SPI block's DR and handshakes as designware::ssi_dma_config
//
// Memory: the engine reaches the host's memory only through RP1's PCIe master and an
// outbound translation this layer does not program (platform::pci_dma's translating
// domain is not built), so every buffer a transfer moves lives in RP1's 64 KiB SRAM, which
// the host reaches through BAR2. A composition places its DMA leases and the channels'
// items there. Known hazard: the host's mapping of BAR2 must be Normal non-cacheable (or
// device) memory, so that the engine and the host see one copy: sram_domain says coherent
// and does no cache maintenance.
//
// Interrupts: the block has one source (Table 7's DMA); route() points it at a line, and
// acknowledge() unmasks it after the channels' users have polled (an axi_dma_queue's poll(),
// an SPI block's): as i2c.hpp's level source.
//
// Context: one core, as gpio.hpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/address.hpp>
#include <vtr/designware/axi_dmac.hpp>
#include <vtr/designware/ssi.hpp>
#include <vtr/designware/ssi_dma.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/rp1/rp1.hpp>

namespace vtr::rp1 {

// RP1's DMA handshake numbers (unverified: Linux include/dt-bindings/mfd/rp1.h's
// RP1_DMA_* list; README, "To verify on hardware").
namespace dreq {
inline constexpr std::uint8_t i2c0_rx = 0x00, spi0_rx = 0x0c, spi0_tx = 0x0d, spi1_rx = 0x0e,
                              spi1_tx = 0x0f, spi2_rx = 0x10, spi2_tx = 0x11, spi3_rx = 0x12,
                              spi3_tx = 0x13, spi4_rx = 0x14, spi4_tx = 0x15, spi5_rx = 0x16,
                              spi5_tx = 0x17, pwm0 = 0x18, uart0_rx = 0x19, uart0_tx = 0x1a,
                              i2s0_rx = 0x1f, i2s0_tx = 0x20, i2s1_rx = 0x21, i2s1_tx = 0x22,
                              i2s2_rx = 0x23, i2s2_tx = 0x24, adc = 0x2f, spi6_rx = 0x32,
                              spi6_tx = 0x33, spi7_rx = 0x34, spi7_tx = 0x35, spi8_rx = 0x36,
                              spi8_tx = 0x37, pio_last = 0x3f;
// I2Cn's RX is i2c0_rx + 2n, its TX one above (I2C0 to I2C5; I2C6 has none).
} // namespace dreq

// SPI instance `id`'s handshake for TX (`tx`) or RX; nothing for a block that is not SPI.
[[nodiscard]] constexpr std::optional<std::uint8_t> spi_dreq(block_id id, bool tx) noexcept {
  std::uint8_t rx = 0;
  switch (id) {
  case block_id::spi0:
    rx = dreq::spi0_rx;
    break;
  case block_id::spi1:
    rx = dreq::spi1_rx;
    break;
  case block_id::spi2:
    rx = dreq::spi2_rx;
    break;
  case block_id::spi3:
    rx = dreq::spi3_rx;
    break;
  case block_id::spi4:
    rx = dreq::spi4_rx;
    break;
  case block_id::spi5:
    rx = dreq::spi5_rx;
    break;
  case block_id::spi6:
    rx = dreq::spi6_rx;
    break;
  case block_id::spi7:
    rx = dreq::spi7_rx;
    break;
  case block_id::spi8:
    rx = dreq::spi8_rx;
    break;
  default:
    return std::nullopt;
  }
  return static_cast<std::uint8_t>(rx + (tx ? 1 : 0));
}

// I²S instance `id`'s handshake for TX (`tx`) or RX; nothing for a block that is not I²S.
[[nodiscard]] constexpr std::optional<std::uint8_t> i2s_dreq(block_id id, bool tx) noexcept {
  std::uint8_t rx = 0;
  switch (id) {
  case block_id::i2s0:
    rx = dreq::i2s0_rx;
    break;
  case block_id::i2s1:
    rx = dreq::i2s1_rx;
    break;
  case block_id::i2s2:
    rx = dreq::i2s2_rx;
    break;
  default:
    return std::nullopt;
  }
  return static_cast<std::uint8_t>(rx + (tx ? 1 : 0));
}

// RP1's SRAM as the engine sees it (see the header comment): `mapping` is the host's view of
// BAR2 (or of the part the composition gives DMA), at `offset` bytes into the SRAM; it must
// outlive the domain. A span outside it is unaddressable.
class sram_domain {
public:
  static constexpr bool coherent = true; // BAR2 mapped non-cacheable (Known hazard)
  sram_domain() noexcept = default;
  explicit sram_domain(std::span<std::byte> mapping, std::uint64_t offset = 0) noexcept
      : base_(mapping.data()), bytes_(mapping.size()), offset_(offset) {}

  std::expected<dma_addr, machine::dma_error> map(const vtr::lease& buffer,
                                                  machine::dma_direction) noexcept {
    return translate(machine::dma_range(buffer));
  }
  void unmap(const vtr::lease&, machine::dma_direction) noexcept {}
  std::expected<dma_addr, machine::dma_error>
  map_static(std::span<const std::byte> region) noexcept {
    return translate(region);
  }
  void unmap_static(std::span<const std::byte>) noexcept {}
  // `region`'s system address, or unaddressable when any of it lies outside the mapping.
  [[nodiscard]] std::expected<dma_addr, machine::dma_error>
  translate(std::span<const std::byte> region) const noexcept {
    const auto at = reinterpret_cast<std::uintptr_t>(region.data());
    const auto lo = reinterpret_cast<std::uintptr_t>(base_);
    if (base_ == nullptr || at < lo || at - lo > bytes_ || region.size() > bytes_ - (at - lo) ||
        offset_ + bytes_ > sram_bytes)
      return std::unexpected(machine::dma_error::unaddressable);
    return dma_addr{system_sram_base + offset_ + (at - lo)};
  }
  [[nodiscard]] std::span<std::byte> mapping() const noexcept { return {base_, bytes_}; }

private:
  std::byte* base_ = nullptr;
  std::size_t bytes_ = 0;
  std::uint64_t offset_ = 0; // the mapping's first byte, into the SRAM
};
static_assert(machine::dma_domain<sram_domain>);

// An SPI block's DR and handshakes for designware::ssi_axi_dma, with `scratch` (8 bytes in the
// SRAM mapping, 4-byte aligned) for its fill and sink words; nothing for a block that is not
// SPI.
template <window W>
[[nodiscard]] std::optional<designware::ssi_dma_config>
ssi_dma_for(const peripheral<W>& spi, std::span<std::byte> scratch,
            std::uint8_t priority = 0) noexcept {
  const auto tx = spi_dreq(spi.id(), true), rx = spi_dreq(spi.id(), false);
  if (!tx || !rx)
    return std::nullopt;
  return designware::ssi_dma_config{.dr =
                                        dma_addr{spi.system_address() + designware::ssi_regs::dr0},
                                    .tx_handshake = *tx,
                                    .rx_handshake = *rx,
                                    .scratch = scratch,
                                    .priority = priority};
}

// The DMA block (see the header comment). Neither copied nor moved: its channels point at
// it. It keeps the block claimed; the chip and the SRAM mapping must outlive it.
template <window W, std::size_t Channels = 8>
class dma_block {
public:
  using controller_type = designware::axi_dmac<W, sram_domain, Channels>;
  using channel_type = typename controller_type::channel;

  // `config`'s channels is capped at Channels.
  dma_block(peripheral<W>&& block, const sram_domain& domain,
            const designware::axi_dmac_config& config = {}) noexcept
      : p_(std::move(block)), domain_(domain), c_(p_.registers(), domain_, config) {}
  dma_block(const dma_block&) = delete;
  dma_block& operator=(const dma_block&) = delete;

  // unsupported for a block that is not the DMA controller; then the controller's start
  // (designware::axi_dmac::start).
  [[nodiscard]] designware::dma_result<void> start() noexcept {
    if (p_.id() != block_id::dma)
      return std::unexpected(designware::dma_error::unsupported);
    return c_.start();
  }
  // Channel `index` with `items` (in the SRAM mapping) for its lists: axi_dmac::claim.
  designware::dma_result<channel_type> claim(unsigned index,
                                             std::span<designware::axi_lli> items) noexcept {
    return c_.claim(index, items);
  }
  // peripheral::route for the block's source.
  template <class L>
  result<void> route(const L& lines, unsigned line) noexcept {
    return p_.route(0, lines, line);
  }
  // After the channels' users have polled: peripheral::acknowledge.
  void acknowledge() noexcept { p_.acknowledge(0); }
  [[nodiscard]] controller_type& controller() noexcept { return c_; }
  [[nodiscard]] const peripheral<W>& block() const noexcept { return p_; }
  [[nodiscard]] sram_domain& domain() noexcept { return domain_; }

private:
  peripheral<W> p_;    // the claim
  sram_domain domain_; // the SRAM mapping, which c_ points at
  controller_type c_;  // over p_'s registers
};

} // namespace vtr::rp1
