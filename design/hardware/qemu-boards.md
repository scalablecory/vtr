# Board validation: the QEMU machines

What the board validation image (`platforms/aarch64-kernel/demo/validate.cpp`, phase
13b) reports on each emulated machine, so the boards of phase 15 can be compared line by
line. Run: `tools/check.py test -p qemu-aarch64-kernel kernel_validate_<machine>_qemu`
(the log is in `build/logs/`). Recorded 2026-12-11.

QEMU 11.1.4 built from source (decision 0049) for all four machines (xlnx-zcu102 since
the rebuild with pixman, 2026-12-11; the table's zcu102 column was recorded on the
system QEMU 8.2.2 and rechecked on 11.1.4).
Trees: ours (`platforms/aarch64-kernel/dts/`) for raspi3b, raspi4b and zcu102; QEMU's
own for virt.

| | raspi3b | raspi4b | virt (`-cpu max`) | xlnx-zcu102 |
|---|---|---|---|---|
| Entered at | EL2 | EL2 | EL1 | EL1 |
| MIDR_EL1 | 0x410fd034 (A53 r0p4) | 0x410fd083 (A72 r0p3) | 0xf0510 (QEMU max) | 0x410fd034 (A53) |
| ID_AA64PFR0_EL1 | 0x2222 | 0x2222 | 0x1301001120110022 | 0x22 (no EL2, EL3) |
| ID_AA64ISAR0_EL1 | 0x11120 | 0x11120 | 0x1221111110312120 | 0x11120 |
| ID_AA64MMFR0_EL1 | 0x1122 | 0x1124 | 0x2100032310201126 | 0x1122 |
| CTR_EL0 | 0x84448004 | 0x8444c004 | 0xb444c004 | 0x84448004 |
| CNTFRQ_EL0 | 62.5 MHz | 62.5 MHz | 1 GHz (62.5 MHz on 8.2) | 62.5 MHz |
| Memory (tree) | 0, 960 MiB | 0, 960 MiB | 0x40000000, 256 MiB | 0, 2048 MiB |
| CPUs (tree) | 4, spin table 0xd8..0xf0 | 4, spin table 0xd8..0xf0 | 1, PSCI HVC | 4, PSCI SMC |
| CPUs started (`kernel_smp_*`) | 4 of 4, entered at EL2 | 4 of 4, entered at EL2 | 4 of 4 (`-smp 4`) | 4 of 4 |
| Doorbell | BCM2836 mailbox 0 | SGI 0 | SGI 0 | SGI 0 |
| Console UART interrupt | BCM2835 `<2 25>` | GIC SPI 121 | GIC SPI 1 | GIC SPI 21 |
| Console | PL011 0x3f201000 (or the mini UART 0x3f215040) | PL011 0xfe201000 | PL011 0x9000000 | Cadence 0xff000000 |
| Interrupts | BCM2836 local 0x40000000 + BCM2835 0x3f00b200 | GIC-400 0xff841000 | GICv2 0x8000000, v2m | GIC-400 0xf9010000 |
| Board revision | 0xa02082 | 0xb03115 | - | - |
| Firmware revision | 0x000548e1 | 0x000548e1 | - | - |
| ARM / VC memory | 0+0x3c000000 / 0x3c000000+0x4000000 | the same | - | - |
| MAC | 52:54:00:12:34:56 (QEMU's default) | the same | - | - |
| Clocks (ARM, core, UART, EMMC) | 700, 350, 3, 50 MHz | the same | - | - |
| SD | SDHCI 0x3f300000 v0x2402; SDHOST 0x3f202000 | SDHCI 0xfe340000 v0x2402 | - | - |
| USB | DWC2 0x3f980000 id 0x4f54294a | DWC2 0xfe980000 id 0x4f54294a | - | - |
| PCI | - | - (QEMU has no BCM2711 PCIe) | 00:00.0 1b36:0008 host bridge | - |
| Ethernet | - | - (no GENET in QEMU) | - | GEM 0xff0b0000 (GEM0), module 0x40070106 |
| PHY (MDIO) | - | - | - | address 23, ID 0x01410cc2 (OUI 0x005043, model 0x0c, rev 2: QEMU's 88E1111-like model), link up 1000 Mb/s full duplex |
| Entropy | BCM2835 RNG | none (RNG200 not modelled) | FEAT_RNG | /chosen/rng-seed (the tree's placeholder, replaced with random bytes by QEMU at reset; decision 0066) |

Differences to look for on hardware:
- QEMU's firmware answers are fixed: the firmware revision, the clocks, the
  temperature (25 C) and the MAC address are QEMU's, not a board's.
- QEMU's raspi4b is a 2 GiB board whose tree we describe as 960 MiB below the VideoCore
  split; the board's firmware passes the full memory map.
- Not modelled, so unchecked: the BCM2711 PCIe and VL805, GENET, RNG200, thermal; the
  watchdog's countdown (QEMU resets at once); on raspi4b the system timer's lines on the
  GIC, which QEMU leaves unwired (only the UARTs, the VideoCore mailbox, SD, USB, DMA
  and I2C reach it); the PL011's DMA requests.
- TCG on an x86 host orders memory more strongly than an A53 or A72: the coherence test
  passing here says nothing about a missing barrier on hardware.
