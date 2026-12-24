# Phase 15f: Raspberry Pi 4B bring-up (M15)

Hardware bring-up on the Raspberry Pi 4B, by phase 15's method (its introduction: the
bring-up image turns the subsystems on in order, the contract suites run on the board as
the third backend, each README's "To verify on hardware" list is walked, and what the
board shows is fixed in the model first, then the driver). It writes no new drivers or
features: the code is 13f's and 13k's (M8). It needs the owner's board. Split from phase
15 on 2026-12-17, one phase per hardware target; the items moved word for word, phase
15's every-board items became one item each per target, and its lists that named several
boards were split by board, each line kept.

## Items

- [ ] The bring-up image on the 4B, to its last step. The results go in
      `design/hardware/`, with each difference from the emulated machine explained. Each
      run is recorded with `tools/boards.py record`.
- [ ] The compositions and contract suites on the 4B, and the DMA, cache-coherency,
      interrupt and reset tests (13k item 3) run on it.
- [ ] Cycle and latency costs on the 4B, with 13k item 4's harness (phase 15's list).
- [ ] Entry from the real firmware on the 4B (13k item 9): the exception level actually
      handed over.
- [ ] Cortex-A72 cache geometry and errata (13k item 10) confirmed on the part.
- [ ] The 13b review's findings only a board can show, on the 4B
      (`plan/reviews/2026-12-11-p13b-devices.md`; fixed per the manuals already):
      - P13B-7: the image's lines invalidated before the caches go on, after a
        chain-load (Pi 4).
- [ ] Wi-Fi and Bluetooth on the 4B: 13k items 19 and 20, on its chip revision.
- [ ] Multimedia on the 4B (optional, last): 13k item 21's drivers.
- From phase 15, Raspberry Pi:
  - [ ] **4B:** the BCM2711 blocks, PCIe with VL805 and xHCI, and GENET with its PHY
        (13k items 11 to 13); then `rpi-4b` (13k item 14).
- [ ] xHCI reads two registers on each pass (WR-H9, M; from the whole-repository review,
      placed by the lead 2026-12-23): `rd(iman)` and `rd(usbsts)` before the event ring
      (`hal/xhci/include/vtr/xhci/detail/xhci_impl.hpp`). On QEMU each read is an exit,
      so measure it there first; change it when USB networking runs on the 4B (the Pi 5,
      15g, has the same controller kind).
