# Phase 12n: Board support pages (M5c)

Added on 2026-12-23 at the owner's request: "Add a phase: board support docs. for every
supported 'board' like a pi3b it should list all the components it uses in a table, along
with a simple indication of support level from 'tested', 'emulated', 'unfinished',
'unstarted', etc. this would be essentially like a progress tracker for maturity on the
platform."

Claude's reading:
- "every supported board" is every board the plan targets: the ones with a platform
  directory (`platforms/rpi-3b`, `platforms/rpi-zero-2w`, `platforms/rp2350-gpsdo-hat`,
  the QEMU boards `platforms/mps2-an505`, `platforms/riscv32-virt`, the x86_64 and aarch64
  UEFI images, `platforms/hyperv-x86_64`) and the planned ones with no code yet (the
  boards of phases 15b to 15h: ESP32, Raspberry Pi 4B and 5, ZCU102), which show as
  unstarted so the tracker shows what is left.
- "all the components it uses" is both what the board's hardware needs (its CPU, timer,
  interrupt controller, UART, GPIO, network, storage, USB, each a row naming the vtr
  component that drives it) and the portable stack the board's image links (executor,
  netstack, TLS, ...).
- As a progress tracker the page is generated from evidence and checked when stale,
  never kept by hand; the levels are defined by that evidence (below).
- Placed in M5c beside 12l, and run by the Windows PC after 12l's batch 0, whose
  generated-status pattern it shares (decided by the lead; the alternative was the Linux
  lead now, beside M5's build worker). The Linux lead runs what needs QEMU boards or
  hardware the PC lacks, as for 12l.

**Reached when** every board above has its generated page, the index lists them all, and
`ci.sh deps` fails when a page is stale.
