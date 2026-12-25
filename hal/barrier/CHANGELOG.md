# Changelog: barrier

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- `dma_order`, `dma_wmb` and `dma_rmb` as the type that `machine::transfers` takes
  (decision 0250).
  Usage guide unchanged: a driver that writes its own ring calls the functions.
- A usage guide (`USAGE.md`) with two examples: a ring of packets, and a test that finds a
  forgotten barrier. It says where a ring like this is not enough: on a board whose device
  does not see the processor's caches.
- First version (phase 13h A5, decision 0095): `dma_wmb`, `dma_rmb` and `dma_mb` with the
  outer-shareable DMBs on AArch64, the GEM driver's private helpers made the one idiom
  for every ring driver; the `VTR_BARRIER_TRACE` test seam and `doorbell_check` for
  register models; `barrier_asm_check`.
