# Phase 15c: ESP32 bring-up

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

Hardware bring-up on the ESP32 (the ESP32-C3 first, 13k item 22's port), by phase 15's
method (its introduction: the bring-up image turns the subsystems on in order, the
contract suites run on the part as the third backend, each README's "To verify on
hardware" list is walked, and what the part shows is fixed in the model first, then the
driver). It writes no new drivers or features: the code is 13k's (M8). It needs the
owner's hardware. Split from phase 15 on 2026-12-17, one phase per hardware target; the
items moved word for word, and the every-board items became one item each per target.

## Items

- [ ] The bring-up image on the ESP32, to its last step. The results go in
      `design/hardware/`, with each difference from the emulated machine explained. Each
      run is recorded with `tools/boards.py record`.
- [ ] The compositions and contract suites on the ESP32, and the DMA, cache-coherency,
      interrupt and reset tests (13k item 3) run on it.
- [ ] Cycle and latency costs on the ESP32, with 13k item 4's harness (phase 15's list).
- From phase 15, Microcontrollers:
  - [ ] ESP32 on a real part (13k item 22's port).
