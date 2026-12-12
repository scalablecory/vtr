# 0066: The Cadence GEM, MDIO and PHY drivers, and entropy on xlnx-zcu102

- Status: proposed
- Date: 2026-12-12
- Phase: 13b

## Context
Phase 13b stands up the Zynq UltraScale+ path on QEMU's `xlnx-zcu102` before hardware:
a driver for the Cadence GEM (the MPSoC's MAC and the Raspberry Pi 5's), an MDIO bus with
clause 22 and 45 PHY drivers, and the M1 web application on GIC-400 and the GEM. The
constraints are decision 0025 (drivers in `hal/`, portable code in `libraries/`),
decision 0039 (DMA domains), the packet contract (`io::packet_device`), strict
pay-for-use, "untrusted input is fuzzed" (descriptor write-backs and PHY registers are
device-written), and "secrets come from entropy". The board has no entropy source QEMU
models: the A53s lack FEAT_RNG, and QEMU's ZynqMP has no TRNG (the CSU's is not
modelled); `board_entropy` reported "none", so the web app could not start there.

Read for this record: QEMU 11.1.4's `hw/net/cadence_gem.c` and `hw/arm/xlnx-zynqmp.c`
(the device actually emulated; no code taken), the Linux `cdns,macb` device tree binding,
IEEE 802.3 clauses 22, 28 (annex 28B: the resolution priority and pause table), 40 and
45, and the device tree `/chosen/rng-seed` convention (U-Boot, Linux).

What QEMU's GEM does that drives the design:
- 64-bit DMA (DMACFG bit 30) makes every descriptor four words; the high address of
  each ring is one register (`TBQPH`, `RBQPH`) shared by all queues.
- The receive engine caches its current descriptor: one found owned by software stops it
  (`RXSTATUS.BNA`) until `NWCTRL` is written with receive enabled.
- The ZynqMP instance has two priority queues whose pointers reset to 0: an unused queue
  must still be given a ring, or the device reads address 0.
- Link changes reach only the PHY registers; no interrupt says so.
- PHY loopback (BMCR bit 14) sends transmitted frames to the receiver.

## Alternatives
Where the PHY code lives:
1. **In the GEM driver.** One component; but every MAC (the GEM, a future DWMAC or the
   Pi 5's RP1, ENETs) would carry its own copy of clause 22 decoding, and a PHY driver
   cannot be tested apart from a MAC.
2. **A portable `phy` library over an MDIO concept** (`libraries/net/phy`): clause 22
   and 45 drivers generic over `mdio_bus`/`mdio45_bus`, the MAC providing the bus. The
   GEM's MDIO port is a few lines in `hal/cadence`. Chosen.

Link detection on the GEM:
- a. the PHY's interrupt: QEMU has none, and on the ZCU102 it is a GPIO this platform
  does not drive;
- b. polling the PHY over MDIO once a second from the composition. Costs one timer
  wakeup a second and up to a second's delay noticing a change. Chosen.

Entropy on xlnx-zcu102:
- i. none: the composition does not run there;
- ii. a constant seed compiled in: every boot draws the same ISN secret and xids;
- iii. the firmware's seed in `/chosen/rng-seed` (as U-Boot and QEMU's virt pass one):
  read once, folded into a 128-bit key, wiped from the tree, expanded with SipHash-2-4 in
  counter mode. Our trees carry a placeholder the test harness overwrites with fresh
  random bytes at every launch (`qemu_run.seeded_dtb`). Chosen, as the last fallback
  after FEAT_RNG and a SoC RNG.

## Decision
- `libraries/net/phy` (component `phy`, portable, header-only): `mdio_bus` and
  `mdio45_bus` concepts, clause 45 over clause 22 (registers 13 and 14),
  `c22_phy<Bus>` (identify, bounded reset, advertisement and restart of
  auto-negotiation, forced 10/100, loopback, status with the annex 28B resolution and
  the pause table, `link_changed()` that reports a latched drop) and `c45_phy<Bus>`
  (identify by the devices-in-package registers, status from the PMA, PCS and AN MMDs).
- `hal/cadence` `gem_device<Bus, Dma>`: one receive and one transmit queue, 64-bit
  descriptors, 2048-byte receive buffers posted one per descriptor (frames over one
  buffer are dropped), copy into a smaller lease, every write-back checked (only posted
  descriptors read, start and end of frame both required, lengths bounded), priority
  queues parked on a used descriptor pair, receive re-enabled after the device stopped
  on a full ring, interrupts for receive (the line is level: the composition reads ISR
  and rearms), transmit completions reclaimed by polling, multicast by an all-ones
  hash, `set_link()` from the PHY's status. `gem_mdio<Bus>` is its MDIO port. The
  driver needs a coherent DMA domain (a `static_assert`).
- The web app on the kernel platform (`examples/web-app/kernel.cpp`,
  `web_app_kernel`): the first GEM in the tree, its SPI bound with `bind_irq`, the PHY
  found by scanning the port and polled once a second.
- `board_entropy` on the kernel platform falls back to `/chosen/rng-seed` (at least 32
  bytes, not the placeholder).

## Consequences
- Any MAC with an MDIO port gets the PHY drivers by satisfying a two-function concept.
- The once-a-second PHY poll is a recurring wakeup in the kernel image (the UEFI image's
  idle test counts none); a PHY interrupt can replace it when a board wires one.
- The rng-seed source is as good as the firmware that wrote the seed and is not
  reseeded: it keys start-up secrets, not long-term keys (a README hazard). A board with
  FEAT_RNG or a SoC RNG never uses it.
- Phase 15 hazards (recorded in `hal/cadence/README.md`): the GEM's transmit clock must
  follow the link speed on silicon (the ZynqMP's CRL_APB GEMx_REF_CTRL, which QEMU does
  not model), descriptors and buffers need non-coherent DMA handling unless the GEM is on
  the CCI, and real PHYs take seconds to negotiate.
- Revisit for checksum offload, jumbo frames, multiple queues (the Pi 5) and a PHY
  interrupt.

## Evidence
- QEMU 11.1.4 source (`~/.local/src/qemu-11.1.4`, read 2026-12-12): `cadence_gem.c`
  (descriptor layout, `gem_get_rx_desc` caching, PHY register defaults 0x1140/0x7969/
  0x0141/0x0CC2, loopback in `gem_transmit`), `xlnx-zynqmp.c` (GEMs at 0xff0b0000 to
  0xff0e0000, SPIs 57/59/61/63, `phy-addr` 23, `num-priority-queues` 2).
- `kernel_gem_zcu102_qemu` (the packet contract on QEMU's GEM, PHY loopback, by
  interrupt), `kernel_validate_zcu102_qemu` (PHY ID and `entropy: rng-seed`),
  `m1_kernel_zcu102` (DHCP, mDNS, HTTP, a link flap).
