# Changelog: devicetree

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `USAGE.md`, the usage guide, with four examples; they replace the one on a made-up tree.
  The README has the common sections, names the hazards "reserved memory is only listed",
  "a sound tree can hold wrong numbers", "`interrupt` reads `interrupts` only",
  "`clock_rate` is wrong behind a clock controller" and "`dma_address` answers for one
  byte", and says that `each_compatible` gives disabled devices too.
- `blob::map_interrupt(nexus, unit, irq)`: an `interrupt-map` lookup (mask, parent
  unit address and interrupt cells; refuses wrong cell counts, dangling phandles and
  truncated maps), for PCI INTx (phase 13f, decision 0090).

- 13b review fixes: `blob::reservation(i)` reads the memory reservation block, which
  `parse` now checks (P13B-3); `dma_address` composes every bus level's `dma-ranges`
  (P13B-13).
- Address translation and references (phase 13b): `blob::cpu_reg` translates a node's
  `reg` through every ancestor's `ranges` (absent ranges: not translatable; empty:
  identity), `dma_address` through `dma-ranges`; `parent`, `lineage`,
  `interrupt_parent`, `interrupt(node, i)` and `clock(node, i)` (the provider's node and
  its specifier cells, sized by `#interrupt-cells` and `#clock-cells`), `clock_rate`
  (a fixed clock, or a gate followed to its parent, bounded), `resolve` (a path or an
  alias, with a `stdout-path` option stripped). `node::dma_range(i)`, `range_of`, an
  empty `node{}` and `operator==`. Fuzzed with QEMU's raspi3b, raspi4b and zcu102 trees
  as new seeds.
- A property length from 0xfffffffd up is refused where `size_t` is 32 bits: its padded
  length wrapped to 0, so parse accepted it and the accessors read ~4 GiB past the blob
  (M3 review M3A-2). The check (`detail::value_fits`) is computed in 64 bits and tested
  with a 32-bit size type on the host.
- `node::range(i)`: the entries of `ranges` (child addresses of one to three cells, a PCI
  phys.hi kept apart), fuzzed with the rest; the AArch64 platform reads the PCI host's
  windows with it (decision 0039).

## 0.1.0 (2026-12-09, phase 8)

- Experimental: a validating, allocation-free reader of flattened device trees (version
  16 and 17): paths, compatibles, phandles, `reg` with the parent's cell counts, typed
  property access.
