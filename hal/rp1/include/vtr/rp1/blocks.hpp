// RP1's identity, its peripheral blocks and its interrupt sources, as the host sees them
// through the PCIe endpoint. Sources: Raspberry Pi, "RP1 Peripherals", build 2023-11-07
// (b9b6f74), release 1.1: 2.2 (Table 1, the address map), 2.3.1 (Table 2, the blocks, their
// bus and whether they have atomic aliases; "The AP accesses Peripherals and Shared SRAM
// over PCIe as offsets from the assigned base addresses in BAR1 and BAR2"), 2.4 (the atomic
// aliases), 2.5 (clocks), 6 (the endpoint: three 32-bit non-prefetchable BARs, MSI-X), 6.2
// (61 vectors connected to interrupt sources; only the USB host vectors are edges).
//
// The datasheet does not number the interrupt sources or name the PCI IDs and CHIP_ID
// values: those (`source_of`, `vendor_id`, `chip_id_c0`) follow the behaviour of the Linux
// rp1 driver and its device-tree bindings, and are in the README's "To verify on hardware"
// list. Nothing here touches a register: rp1.hpp drives the endpoint.
#pragma once

#include <array>
#include <cstdint>

namespace vtr::rp1 {

// PCI identity (the Linux driver's match: vendor 0x1de4, device 0x0001; revision 2 is
// the C0 stepping fitted to production Pi 5s).
inline constexpr std::uint16_t vendor_id = 0x1de4, device_id = 0x0001;
inline constexpr std::uint8_t revision_c0 = 2;
// SYSINFO CHIP_ID (BAR1 + 0): C0 and the B0 engineering stepping, which is refused.
inline constexpr std::uint32_t chip_id_c0 = 0x20001927, chip_id_b0 = 0x10001927;

// RP1 addresses: the processor view of a block (Table 2's "Address") is 0x4000_0000 plus
// its BAR1 offset; RP1's own DMA masters use the 40-bit system view (Table 1, 2.3.1).
inline constexpr std::uint32_t peripheral_base = 0x4000'0000;
inline constexpr std::uint64_t system_peripheral_base = 0xc0'4000'0000ull;
inline constexpr std::uint64_t system_sram_base = 0xc0'2000'0000ull;
// BAR1 while RP1's firmware has not run is 64 KiB or less (the Linux driver refuses it as
// "Not initialised"); once it has, it holds every block below. BAR2 is the 64 KiB SRAM.
inline constexpr std::uint64_t bar1_uninitialised_max = 64 * 1024;
inline constexpr std::uint64_t sram_bytes = 64 * 1024;
inline constexpr unsigned peripheral_bar = 1, sram_bar = 2;

// Every block of Table 2 the host reaches through BAR1, in address order, and the shared
// SRAM behind BAR2. `exac` (0x4040_0000) lies past a 4 MiB BAR1 and is not listed.
enum class block_id : std::uint8_t {
  sysinfo,
  syscfg,
  otp,
  power,
  resets,
  clocks_main,
  clocks_video,
  pll_sys,
  pll_audio,
  pll_video,
  uart0,
  uart1,
  uart2,
  uart3,
  uart4,
  uart5,
  spi8,
  spi0,
  spi1,
  spi2,
  spi3,
  spi4,
  spi5,
  spi6,
  spi7,
  i2c0,
  i2c1,
  i2c2,
  i2c3,
  i2c4,
  i2c5,
  i2c6,
  audio_in,
  audio_out,
  pwm0,
  pwm1,
  i2s0,
  i2s1,
  i2s2,
  timer,
  sdio0_cfg,
  sdio1_cfg,
  busfabric_monitor,
  busfabric_axishim,
  adc,
  io_bank0,
  io_bank1,
  io_bank2,
  sys_rio0,
  sys_rio1,
  sys_rio2,
  pads_bank0,
  pads_bank1,
  pads_bank2,
  pads_eth,
  eth,
  eth_cfg,
  pcie,
  mipi0_csidma,
  mipi0_csihost,
  mipi0_dsidma,
  mipi0_dsihost,
  mipi0_cfg,
  mipi0_isp,
  mipi1_csidma,
  mipi1_csihost,
  mipi1_dsidma,
  mipi1_dsihost,
  mipi1_cfg,
  mipi1_isp,
  video_out_cfg,
  video_out_vec,
  video_out_dpi,
  xosc,
  watchdog,
  dma_tick,
  usbhost0_cfg,
  usbhost1_cfg,
  rosc0,
  rosc1,
  vbusctrl,
  ticks,
  pio,
  sdio0,
  sdio1,
  dma,
  usbhost0,
  usbhost1,
  shared_sram,
};
inline constexpr unsigned block_count = static_cast<unsigned>(block_id::shared_sram) + 1;

// The clock that times a block's interface (2.5.5: SPI masters and I²C from clk_sys, the
// UARTs' baud clock clk_uart, the PWMs clk_pwm; 2.5.4: the audio clocks). A block 2.5
// does not place is taken to run from clk_sys. `none`: the block has no clock a driver
// needs (the SRAM).
enum class clock_id : std::uint8_t {
  xosc,
  sys,
  slow_sys,
  dma,
  uart,
  eth,
  pwm0,
  pwm1,
  audio_in,
  audio_out,
  i2s,
  adc,
  eth_tsu,
  sdio_timer,
  sdio_alt_src,
  none,
};
inline constexpr unsigned clock_count = static_cast<unsigned>(clock_id::none);

// What the endpoint knows of a block: where it is in its BAR, how big its window is, whether
// it has 2.4's aliases, its interrupt sources (MSI-X vectors first_source to first_source +
// sources - 1) and its clock.
struct block_info {
  std::uint32_t offset = 0; // from its BAR's base (BAR1; BAR2 for the SRAM)
  std::uint32_t bytes = 0;  // its window: 16 KiB on APB and AHB, 1 MiB on AXI, 64 KiB SRAM
  bool atomic = false;      // +0x1000 XOR, +0x2000 set, +0x3000 clear (2.4)
  std::uint8_t first_source = 0;
  std::uint8_t sources = 0;
  clock_id clock = clock_id::sys;
};

// The 61 interrupt sources (6.2), numbered as the MSI-X vectors they drive.
inline constexpr unsigned source_count = 61;
// 6.2's note: the USB host controllers' vectors (USBHOST0 and USBHOST1, five each) are
// edges; every other source is a level that stays high while its block's interrupt does.
[[nodiscard]] constexpr bool edge_source(unsigned source) noexcept {
  return source >= 30 && source < 40;
}

namespace detail {
constexpr block_info apb(std::uint32_t off, bool atomic, unsigned first = 0, unsigned n = 0,
                         clock_id c = clock_id::sys) noexcept {
  return {off, 0x4000, atomic, static_cast<std::uint8_t>(first), static_cast<std::uint8_t>(n), c};
}
using enum clock_id;
inline constexpr std::array<block_info, block_count> blocks{{
    apb(0x0'0000, true),
    apb(0x0'8000, true, 58, 1),
    apb(0x0'c000, true),
    apb(0x1'0000, true),
    apb(0x1'4000, true),
    apb(0x1'8000, true, 59, 1),
    apb(0x1'c000, true),
    apb(0x2'0000, true),
    apb(0x2'4000, true),
    apb(0x2'8000, true),
    // uart0 to uart5
    apb(0x3'0000, false, 25, 1, uart),
    apb(0x3'4000, false, 42, 1, uart),
    apb(0x3'8000, false, 43, 1, uart),
    apb(0x3'c000, false, 44, 1, uart),
    apb(0x4'0000, false, 45, 1, uart),
    apb(0x4'4000, false, 46, 1, uart),
    // spi8, spi0 to spi7
    apb(0x4'c000, false, 56, 1),
    apb(0x5'0000, false, 19, 1),
    apb(0x5'4000, false, 20, 1),
    apb(0x5'8000, false, 21, 1),
    apb(0x5'c000, false, 22, 1),
    apb(0x6'0000, false, 23, 1),
    apb(0x6'4000, false, 24, 1),
    apb(0x6'8000, false, 54, 1),
    apb(0x6'c000, false, 55, 1),
    // i2c0 to i2c6
    apb(0x7'0000, false, 7, 1),
    apb(0x7'4000, false, 8, 1),
    apb(0x7'8000, false, 9, 1),
    apb(0x7'c000, false, 10, 1),
    apb(0x8'0000, false, 11, 1),
    apb(0x8'4000, false, 12, 1),
    apb(0x8'8000, false, 13, 1),
    // audio_in, audio_out, pwm0, pwm1, i2s0 to i2s2, timer
    apb(0x9'0000, true, 3, 1, audio_in),
    apb(0x9'4000, true, 4, 1, audio_out),
    apb(0x9'8000, true, 5, 1, pwm0),
    apb(0x9'c000, true, 41, 1, pwm1),
    apb(0xa'0000, false, 14, 1, i2s),
    apb(0xa'4000, false, 15, 1, i2s),
    apb(0xa'8000, false, 16, 1, i2s),
    apb(0xa'c000, true, 26, 4),
    // sdio0_cfg, sdio1_cfg, busfabric_monitor, busfabric_axishim, adc
    apb(0xb'0000, true),
    apb(0xb'4000, true),
    apb(0xc'0000, true),
    apb(0xc'4000, true),
    apb(0xc'8000, true, 52, 1, adc),
    // io_bank0 to io_bank2, sys_rio0 to sys_rio2, pads_bank0 to pads_bank2, pads_eth
    apb(0xd'0000, true, 0, 1),
    apb(0xd'4000, true, 1, 1),
    apb(0xd'8000, true, 2, 1),
    apb(0xe'0000, true),
    apb(0xe'4000, true),
    apb(0xe'8000, true),
    apb(0xf'0000, true),
    apb(0xf'4000, true),
    apb(0xf'8000, true),
    apb(0xf'c000, true),
    // eth, eth_cfg, pcie (the endpoint's own PCIE_CFG; source 53 is PCIE_OUT)
    apb(0x10'0000, false, 6, 1, eth),
    apb(0x10'4000, true, 0, 0, eth_tsu),
    apb(0x10'8000, true, 53, 1),
    // mipi0: csidma, csihost, dsidma, dsihost, cfg, isp; then mipi1
    apb(0x11'0000, false),
    apb(0x11'4000, false),
    apb(0x11'8000, false),
    apb(0x11'c000, false),
    apb(0x12'0000, true, 47, 1),
    apb(0x12'4000, false),
    apb(0x12'8000, false),
    apb(0x12'c000, false),
    apb(0x13'0000, false),
    apb(0x13'4000, false),
    apb(0x13'8000, true, 48, 1),
    apb(0x13'c000, false),
    // video_out_cfg, video_out_vec, video_out_dpi
    apb(0x14'0000, true, 49, 1),
    apb(0x14'4000, true),
    apb(0x14'8000, true),
    // xosc, watchdog, dma_tick, usbhost0_cfg, usbhost1_cfg, rosc0, rosc1, vbusctrl, ticks, pio
    apb(0x15'0000, true, 0, 0, xosc),
    apb(0x15'4000, true),
    apb(0x15'8000, true),
    apb(0x16'0000, true),
    apb(0x16'4000, true),
    apb(0x16'8000, true),
    apb(0x16'c000, true),
    apb(0x17'0000, true, 60, 1),
    apb(0x17'4000, true),
    apb(0x17'8000, true, 50, 2),
    // sdio0, sdio1, dma (AHB)
    apb(0x18'0000, false, 17, 1),
    apb(0x18'4000, false, 18, 1),
    apb(0x18'8000, false, 40, 1, clock_id::dma),
    // usbhost0, usbhost1 (AXI3, 1 MiB each)
    {0x20'0000, 0x10'0000, false, 30, 5, sys},
    {0x30'0000, 0x10'0000, false, 35, 5, sys},
    // the shared SRAM, all of BAR2
    {0, 0x1'0000, false, 0, 0, none},
}};
} // namespace detail

[[nodiscard]] constexpr const block_info& info(block_id block) noexcept {
  return detail::blocks[static_cast<unsigned>(block)];
}
// The BAR a block is reached through.
[[nodiscard]] constexpr unsigned bar_of(block_id block) noexcept {
  return block == block_id::shared_sram ? sram_bar : peripheral_bar;
}
// The block's address in RP1's 40-bit system map: what RP1's DMA controller is given as a
// peripheral's FIFO address (2.3.1).
[[nodiscard]] constexpr std::uint64_t system_address(block_id block) noexcept {
  return (block == block_id::shared_sram ? system_sram_base : system_peripheral_base) +
         info(block).offset;
}

// The clocks' rates as RP1's firmware and the Pi 5's device tree leave them (2.5.2: clk_sys
// 200 MHz; 2.5.4: audio in 76.8 MHz, audio out 153.6 MHz; 2.5.5: clk_uart 48 MHz; the
// others the device tree's assigned rates). 0: no rate is documented (clk_dma, clk_i2s,
// clk_adc); a driver needing one is given it by the composition (chip::set_clock_hz).
inline constexpr std::array<std::uint32_t, clock_count> default_clock_hz{
    50'000'000,  // xosc (2.5: the 50 MHz crystal)
    200'000'000, // sys
    50'000'000,  // slow_sys
    0,           // dma
    48'000'000,  // uart
    125'000'000, // eth (2.5.3)
    50'000'000,  // pwm0
    50'000'000,  // pwm1
    76'800'000,  // audio_in
    153'600'000, // audio_out
    0,           // i2s
    0,           // adc
    50'000'000,  // eth_tsu
    1'000'000,   // sdio_timer
    200'000'000, // sdio_alt_src
};

} // namespace vtr::rp1
