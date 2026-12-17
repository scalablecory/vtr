# 0066: The Cadence GEM, MDIO and PHY drivers, and entropy on xlnx-zcu102

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-12
- Phase: 13b
- Governs: `examples/web-app/`, `hal/cadence/`, `libraries/net/phy/`,
  `platforms/aarch64-kernel/`, `tools/test-runner/`, `tools/test-runner/qemu_run.py`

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
  counter mode. QEMU's arm boot code overwrites every `rng-seed` property of a tree it
  loads with `-dtb` with random bytes of the same length at each reset
  (`hw/arm/boot.c` registers `qemu_fdt_randomize_seeds` as a reset handler; the bytes
  come from `qemu_guest_getrandom`, deterministic under `-seed`), so our tree carries a
  64-byte placeholder for QEMU to fill and the harness writes nothing. On a board the
  bootloader must replace it; a placeholder left as it is (it starts "vtr:"), a seed of
  one byte repeated (a firmware that zeroed or never filled it) or one shorter than 32
  bytes is refused, and entropy then fails rather than weakens. Chosen, as the last
  fallback after FEAT_RNG and a SoC RNG.

## Decision
- **1.** `libraries/net/phy` (component `phy`, portable, header-only): `mdio_bus` and
  `mdio45_bus` concepts, clause 45 over clause 22 (registers 13 and 14),
  `c22_phy<Bus>` (identify, bounded reset, advertisement and restart of
  auto-negotiation, forced 10/100, loopback, status with the annex 28B resolution and
  the pause table, `link_changed()` that reports a latched drop) and `c45_phy<Bus>`
  (identify by the devices-in-package registers, status from the PMA, PCS and AN MMDs).
- **2.** `hal/cadence` `gem_device<Bus, Dma>`: one receive and one transmit queue, 64-bit
  descriptors, 2048-byte receive buffers posted one per descriptor (frames over one
  buffer are dropped), copy into a smaller lease, every write-back checked (only posted
  descriptors read, start and end of frame both required, lengths bounded), priority
  queues parked on a used descriptor pair, receive re-enabled after the device stopped
  on a full ring (decided after the buffers are posted, from `RXSTATUS.BNA`: the device
  runs concurrently and may stop at the first one while it is being posted),
  interrupts for receive and for transmit completion and the transmitter stopping (the
  line is level: the composition calls `acknowledge()` and rearms; the status is
  cleared by the read, or written back on a GEM built clear-on-write, design
  configuration 1 bit 23), transmit started again when frames are queued and the
  transmitter is idle (a start written while it is busy is lost on silicon), the
  transmit ring reset after a transmit error (the device's queue pointer returns to the
  base: queued frames are dropped and counted), the MDC divider from the pclk when the
  composition gives it, multicast by an all-ones hash, `set_link()` from the PHY's
  status. Descriptor words and doorbells are ordered with outer-shareable barriers
  (`dmb oshst`, `dmb oshld`, `dmb osh` on AArch64): the GEM is not in the CPUs'
  inner-shareable domain, so a C++ fence (`dmb ish`) does not order for it.
  `gem_mdio<Bus>` is its MDIO port. The driver needs a coherent DMA domain (a
  `static_assert`).
- **3.** The web app on the kernel platform (`examples/web-app/kernel.cpp`,
  `web_app_kernel`): the first GEM the tree enables (`board::find_gem`, which honours
  `status`, the `phy-handle` and the `pclk` clock), its SPI bound with `bind_irq`, the
  PHY its `phy-handle` names (else the first found on the port), polled once a second
  while it answers and with a doubling interval up to 64 s while it does not
  (`phy::poll_backoff`).
- **4.** `board_entropy` on the kernel platform falls back to `/chosen/rng-seed` (at least 32
  bytes, not the placeholder, not one byte repeated).

## Consequences
- Any MAC with an MDIO port gets the PHY drivers by satisfying a two-function concept.
- The once-a-second PHY poll is a recurring wakeup in the kernel image (the UEFI image's
  idle test counts none); a PHY interrupt can replace it when a board wires one. While
  the link is up a poll is up to 8 MDIO frames, each a busy-wait of about 26 us on
  silicon (MDC 2.5 MHz): about 0.2 ms of the single core a second. A stuck port costs
  one bounded wait (up to 100,000 status reads, 10 to 20 ms on silicon, far more under
  TCG) per poll, and the backoff spaces those polls to one per 64 s.
- Transmit interrupts add a wake per burst sent (on QEMU per frame: its transmit runs
  inside the start write); in exchange a lease sent comes back without waiting for
  receive traffic or the PHY poll.
- The rng-seed source is as good as the firmware that wrote the seed and is not
  reseeded: it keys start-up secrets, not long-term keys (a README hazard). A board with
  FEAT_RNG or a SoC RNG never uses it. On QEMU the placeholder never reaches the guest,
  so `kernel_validate_zcu102_qemu`'s `entropy: rng-seed` shows QEMU's randomization
  works; the refusal of the placeholder is tested on the host (`aarch64_kernel_board_test`)
  and matters on a board whose bootloader leaves it.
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
- QEMU 11.1.4 `hw/arm/boot.c` (`qemu_register_reset_nosnapshotload(qemu_fdt_randomize_seeds,
  ...)`) and `system/device_tree.c` (`qemu_fdt_randomize_seeds`: every property named
  `rng-seed` filled by `qemu_guest_getrandom_nofail`), read 2026-12-12; the review
  `plan/reviews/2026-12-12-p13b-gem-phy.md` (P13BG-2) dumped guest memory and found the
  placeholder replaced.
- The GEM's transmit restart, transmit error reset, clear-on-write interrupt status and
  MDC table follow UG1085's GEM chapter and register reference and the behaviour Linux's
  `macb` driver documents for them (no code taken); each is tested against the register
  model (`cadence_gem_test`), which gained lost starts, failing frames, a clear-on-write
  status and MDIO frames that take time.

## Revisions
- 2026-12-12, after the review `plan/reviews/2026-12-12-p13b-gem-phy.md`: the entropy
  premise corrected (QEMU randomizes the seed; `qemu_run.seeded_dtb` removed); the
  receive restart decided after posting (P13BG-1); `find_gem` honours `status` and
  `phy-handle` (P13BG-3); transmit restart and error reset, the clear-on-write status,
  the MDC divider and transmit interrupts (P13BG-4, 5, 6, 8, 9); outer-shareable
  barriers (P13BG-7); a seed of one byte repeated refused (P13BG-11); the PHY poll's
  backoff (P13BG-12). Still `proposed`.
