#!/usr/bin/env python3
"""Writes designware_fuzz's seed corpus (fuzz/corpus/).

Usage: designware_seeds.py [OUT_DIR]

A seed is byte 0 (bit 5: DMA, else bit 4: I2S, else bit 0: SPI, else I2C; bits 1 to 2:
the message, I2C write, read, write_read, probe, SPI write, read, write_read, exchange, I2S
write, read, both, target-role write, or DMA copy, to a peripheral, from one, decoders
only; bit 3: by interrupt), then one little-endian dword per hostile register read, in the
order designware_fuzz.cpp's controllers make them (the I2C status registers and recovery
lines, the SPI status registers and DR, the I2S ISR, overflow registers and receive
buffers; for DMA the decoders' inputs, then the DMAC's registers and the items written
back after each enable).
"""
import os
import struct
import sys

# DW_apb_i2c (RP2350 datasheet 12.2.17).
TX_ABRT, STOP_DET = 1 << 6, 1 << 9
ADDR_NOACK, TXDATA_NOACK, ARB_LOST = 1 << 0, 1 << 3, 1 << 12
# DW_apb_ssi (RP2040 datasheet 4.10.13).
SR_BUSY = 1 << 0
# DW_apb_i2s ISR (unverified: Linux sound/soc/dwc/local.h).
RXDA, RXFO, TXFE, TXFO = 1 << 0, 1 << 1, 1 << 4, 1 << 5
ALL_ONES = 0xffffffff


def seed(head, *dwords):
    return bytes([head]) + b''.join(struct.pack('<I', d & 0xffffffff) for d in dwords)


def i2c(message, irqs=False):
    return (message << 1) | (8 if irqs else 0)


def spi(message, irqs=False):
    return 1 | (message << 1) | (8 if irqs else 0)


def i2s(message, irqs=False):
    return 16 | (message << 1) | (8 if irqs else 0)


def dma(message, irqs=False):
    return 32 | (message << 1) | (8 if irqs else 0)


# DW_axi_dmac (unverified: Linux dw-axi-dmac.h): channel interrupt bits.
DMA_TFR, SRC_SLV_ERR, LLI_VALID_HI = 1 << 1, 1 << 7, 1 << 31
# The DMA decoders' inputs: INTSTATUS, 128 dwords of items (8 x 64 bytes), width, status,
# total. An item whose CTL_HI (dword 7) has LLI_VALID clear counts as written back.
DMA_DONE_ITEMS = [0] * 128
DMA_LIVE_ITEMS = ([0] * 7 + [LLI_VALID_HI] + [0] * 8) * 8


def dma_prefix(intstatus=0, items=DMA_DONE_ITEMS, width=2, status=5, total=64):
    return [intstatus, *items, width, status, total]


# I2C, per poll while running: IC_RAW_INTR_STAT, then RXFLR and TXFLR (or, on TX_ABRT,
# IC_TX_ABRT_SOURCE then RXFLR); before running, IC_ENABLE_STATUS.
SEEDS = {
    'i2c-write-done': seed(i2c(0), 0, 0, 0, 0, STOP_DET, 0, 0),
    'i2c-addr-nack': seed(i2c(0), 0, TX_ABRT, ADDR_NOACK | (39 << 23), 0),
    'i2c-data-nack-flush': seed(i2c(0), 0, TX_ABRT, TXDATA_NOACK | (8 << 23), 0),
    'i2c-arb-lost-lines': seed(i2c(2), 0, TX_ABRT, ARB_LOST, 0, 1, 1, 0, 0, 1, 1),
    'i2c-never-disables': seed(i2c(1), *([1] * 64)),
    'i2c-gone': seed(i2c(1), 0, ALL_ONES),
    'i2c-levels-past-depth': seed(i2c(1), 0, 0, 200, 300),
    'i2c-read-irq': seed(i2c(1, True), 0, 0, 32, 0, 0, 8, 0),
    'i2c-probe-flush-huge': seed(i2c(3), 0, TX_ABRT, ADDR_NOACK | (0x1ff << 23), 33),
    # SPI, per poll while running: RISR, RXFLR, (TXFLR,) DR per word, SR once all are back.
    'spi-write-done': seed(spi(0), 0, 32, *([0] * 32), 0),
    'spi-rxo': seed(spi(1), 1 << 3, 0),
    'spi-gone': seed(spi(3), ALL_ONES),
    'spi-busy-forever': seed(spi(2), *([0, 0] * 8), *([SR_BUSY] * 64)),
    'spi-level-past-depth': seed(spi(0, True), 0, 1000),
    # I2S, per poll while a direction runs: ISR (and ROR or TOR on an overflow), then LRBR
    # and RRBR per frame read; a read starts with ROR and ISR.
    'i2s-write-done': seed(i2s(0), *([TXFE] * 8)),
    'i2s-read-rxda': seed(i2s(1), 0, RXDA, *range(16), RXDA, *range(16, 32)),
    'i2s-txfo': seed(i2s(0), TXFO, 1),
    'i2s-rxfo': seed(i2s(1), 0, RXFO, 1, RXFO, 1),
    'i2s-gone': seed(i2s(2), ALL_ONES),
    'i2s-target-silent': seed(i2s(3, True), *([0] * 8)),
    'i2s-both-irq': seed(i2s(2, True), *(([TXFE | RXDA] + list(range(16))) * 4)),
    # DMA: after the prefix, the DMAC's reads (INTSTATUS, CHEN, STATUS) and the items
    # written back at each enable.
    'dma-decoders-gone': seed(dma(3), *dma_prefix(ALL_ONES, DMA_LIVE_ITEMS, 4, ALL_ONES, 4095)),
    'dma-copy-done': seed(dma(0), *dma_prefix(), *DMA_DONE_ITEMS, *([DMA_TFR, 0] * 32)),
    'dma-copy-gone': seed(dma(0), *dma_prefix(), *([ALL_ONES] * 200)),
    'dma-copy-error': seed(dma(0), *dma_prefix(), *([SRC_SLV_ERR] * 200)),
    'dma-never-stops': seed(dma(0), *dma_prefix(), *DMA_LIVE_ITEMS, *([1] * 2000)),
    'dma-to-peripheral-irq': seed(dma(1, True), *dma_prefix(), *DMA_DONE_ITEMS,
                                  *([DMA_TFR, 0, 3] * 16)),
    'dma-from-peripheral-hostile-status': seed(dma(2), *dma_prefix(), *DMA_LIVE_ITEMS,
                                               *([DMA_TFR, 0, ALL_ONES] * 16)),
}


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), 'corpus')
    os.makedirs(out, exist_ok=True)
    for name, data in SEEDS.items():
        with open(os.path.join(out, name), 'wb') as f:
            f.write(data)
    print(f'{len(SEEDS)} seeds in {out}')


if __name__ == '__main__':
    main()
