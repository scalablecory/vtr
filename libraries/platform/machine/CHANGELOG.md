# Changelog: machine

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased (phase 8)

- Breaking (decision 0039): `dma_mapper` is replaced by `dma_domain`, one device's view
  of memory, whose `map` and `map_static` take a direction and can fail
  (`dma_error::unaddressable`, `exhausted`) and return a typed `dma_addr`; the domain
  owns translation, cache maintenance and how long an address stays valid.
  `linear_dma_domain<Memory>` translates through one window (`dma-ranges`, a DMA mask)
  over a platform's `dma_memory` policy. `mmio_mapper` takes a `phys_addr`, and
  `msi_message::address` is a `dma_addr`.

## 0.1.0 (2026-12-08, phase 7)

- Experimental: the machine-service concepts of decision 0025 (`dma_mapper` with a coherence trait, `mmio_mapper`, `interrupt_lines` with sink registration, `console`) and the list of every HAL concept.
