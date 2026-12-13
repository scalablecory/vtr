# devicetree

Status: experimental (0.1.0).

Names: target `vtr::devicetree`, include `<vtr/devicetree/...>`, namespace `vtr::devicetree`.

A reader of flattened device trees (Devicetree Specification 0.4, chapter 5): the
firmware's description of an Arm machine (RAM, CPUs, interrupt controller, timer, UART,
PCIe host bridge, PSCI). The AArch64 platform reads the tree UEFI hands over in its
configuration table; the same reader serves a direct (`-kernel`) boot.

`vtr/devicetree/devicetree.hpp`:
- `blob::parse(bytes)` validates the blob once (below) and returns a `blob` or an `error`
  (`describe(e)` names it).
- `blob::root`, `find_path("/cpus/cpu@0")` (a component without a unit address matches the
  first sibling with one), `each_node`, `each_compatible(s, f)`, `by_phandle(ph)`.
- `node::name`, `find(prop)`, `each_property`, `each_child`, `compatible(s)`,
  `reg(i)` (decoded with the parent's `#address-cells` and `#size-cells`, 2 and 1 when
  absent), `range(i)` (an entry of `ranges`: child address in the node's own cells, one
  to three, a PCI phys.hi kept apart; parent address in the parent's; size in the
  node's), `address_cells`, `size_cells`, `phandle`.
- `property::cell(i)`, `number(i, n)` (one or two cells), `string()` (the first string,
  absent unless NUL-terminated), `has_string(s)` (a string list).
- `blob::cpu_reg(n, i)` (a `reg` entry translated through every bus's `ranges`),
  `dma_address(n, phys)` (what a DMA master at `n` puts on its bus: through every bus
  level's `dma-ranges`, root first), `interrupt`, `clock`, `clock_rate`, `resolve`,
  `map_interrupt(nexus, unit, irq)` (one `interrupt-map` lookup, masked by
  `interrupt-map-mask`; Devicetree Specification 2.4.3), and `reservation(i)` (the
  header's memory reservation block, `/memreserve/`).

Untrusted input: the blob (fuzz target `devicetree_fuzz`). `parse` checks the header
(magic, version 16 or 17, totalsize within the bytes, each block inside totalsize and
past the header, the structure block 4-aligned, the reservation block 8-aligned and
terminated inside the blob) and walks every token: names terminated
inside their block, property lengths inside the block, name offsets inside the strings
block, one root, depth at most `max_depth` (32), balanced nodes, `FDT_END` last. The
accessors then read only what `parse` checked.
Footprint gate: `devicetree_footprint`

## Ownership, cancellation, allocation

Nothing is allocated or copied: `blob`, `node` and `property` are small values holding
spans into the bytes given to `parse`, which must outlive them. No coroutines.

## Limits and frames

Nesting at most 32 levels (`max_depth`). `reg` decodes one or two cells per address and
size (wider cell counts give no entry). Lookups are linear walks of the structure block
(`find_path` walks each level's children, `by_phandle` the whole tree): boot-time code,
not a hot path. `each_node` recurses once per level, so its stack is bounded by
`max_depth`.

## Known hazards

- The memory reservation block is read (`blob::reservation(i)`, checked by `parse`:
  8-byte aligned, past the header, its terminating pair inside the blob) but excluding
  it is the caller's: `platforms/aarch64-kernel` does (with `/reserved-memory`); the
  UEFI platform takes RAM from the UEFI memory map, which already excludes them.
- `map_interrupt` does one level: a map whose parent is itself a nexus is the caller's
  to follow (none on the machines here). `cpu_reg` and `dma_address` translate through
  every bus level's `ranges` and `dma-ranges` (the PCIe host driver decodes its own
  `ranges`).

## Not supported

- Writing or editing trees, overlays, `/aliases` resolution in `find_path`, and version
  1 to 15 blobs.

## Benchmarks

2026-12-09, Intel Core i7-4810MQ (2.8 GHz, not pinned), clang 20 optimized (linux-clang),
median of 5 per run, fastest of 3 runs, under the machine lock at a load average of 1.0
to 1.2 (`devicetree_bench`):

| Benchmark | ns/op |
|---|---|
| parse (validate) a virt-like tree | 345.7 |
| boot lookups (memory, stdout-path, GIC, timer) | 2613.4 |

## Verification

- `devicetree_test`: a virt-like tree (paths with and without unit addresses, compatible
  lists, `reg` with the parent's cells and the defaults, phandles, stopping walks early);
  QEMU's own `virt` tree (`dumpdtb`, kept as the fuzz seed `qemu_virt`): RAM, the
  `stdout-path` UART, the GIC, the timer's PPIs, PSCI and the ECAM host bridge; each
  malformed blob refused with its reason (header fields, truncation, unknown tokens,
  unbalanced and second roots, properties outside a node, a missing `FDT_END`, depth
  32 accepted and 33 refused, a property length or name offset outside its block, an
  unterminated node name); unterminated strings.
- `devicetree_fuzz`: every accessor over every node of whatever `parse` accepts.
