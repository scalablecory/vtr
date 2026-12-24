# devicetree

Status: experimental (0.1.0).

Names: target `vtr::devicetree`, include `<vtr/devicetree/...>`, namespace
`vtr::devicetree`.

A reader of flattened device trees (Devicetree Specification 0.4, chapter 5): the
firmware's description of an Arm machine (RAM, CPUs, interrupt controller, timer, UART,
PCIe host bridge, PSCI), from UEFI's configuration table or a direct (`-kernel`) boot.
Portable, header-only and without allocation. It does not write or edit trees.
[USAGE.md](USAGE.md) shows it in use.

- One check of the whole blob, then accessors that stay inside it.
- Nodes by path, by alias, by `compatible`, by phandle, or all of them in order.
- Properties as cells, 64-bit numbers, strings and string lists; `reg`, `ranges` and
  `dma-ranges` decoded with the cell counts that apply.
- A device's registers as the CPU sees them, through every bus's `ranges`, and memory as
  a DMA master at a node sees it.
- A device's interrupts, from `interrupts-extended` or `interrupts` and through an
  `interrupt-map`; its clocks, and their rates where the tree says them.
- The memory reservation block.

API: `vtr/devicetree/devicetree.hpp` (`blob`, `node`, `property`, `reg_entry`,
`range_entry`, `max_depth`), which includes `vtr/devicetree/error.hpp` (`error`,
`describe`).

- `blob::parse(bytes)` returns a `blob` or an `error`; `describe(error)` says it in words.
- `blob`: `root`, `find_path("/cpus/cpu@0")` (a component without a unit address matches
  the first sibling with one), `resolve` (a path or an alias, up to a `stdout-path`'s
  options), `each_node`, `each_compatible`, `by_phandle`, `parent`, `lineage`;
  `cpu_reg(n, i)`, `dma_address(n, phys)`, `interrupt(n, i)`, `interrupt_parent(n)`,
  `map_interrupt(nexus, unit, irq)` (Devicetree Specification 2.4.3), `clock(n, i)`,
  `clock_rate(n, i)`, `reservation(i)`.
- `node`: `name`, `find`, `each_property`, `each_child`, `compatible`, `reg(i)` (2 address
  cells and 1 size cell when the parent says none), `range(i)` and `dma_range(i)` (a PCI
  phys.hi kept apart), `phandle`, the cell counts.
- `property`: `cells`, `cell(i)`, `number(i, n)`, `string()` (the first string, absent
  unless NUL-terminated), `has_string(s)`.

Examples: `examples/devicetree_board.cpp` (what a board is),
`examples/devicetree_driver.cpp` (what a driver needs of it),
`examples/devicetree_damaged.cpp` (trees with a byte wrong or an end missing),
`examples/devicetree_image.cpp` (from a boot loader's pointer; booted by
`kernel_guides_virt_qemu`).

Untrusted input: the blob; fuzzed by `devicetree_fuzz`.
Footprint gate: `devicetree_footprint`.

`parse` checks the header (magic, version 16 or 17, totalsize within the bytes, each block
inside totalsize and past the header, the structure block 4-aligned, the reservation block
8-aligned and terminated inside the blob) and walks every token: names terminated inside
their block, property lengths inside the block, name offsets inside the strings block, one
root, depth at most `max_depth`, balanced nodes, `FDT_END` last. The accessors then read
only what `parse` checked.

## Ownership, cancellation, allocation

Nothing is allocated or copied: `blob`, `node` and `property` are small values holding
spans into the bytes given to `parse`, which must outlive them. Nothing throws, blocks or
is cancellable. The walks are `noexcept`, the caller's function included: an exception out
of it terminates.

## Limits and frames

Nesting at most 32 levels (`max_depth`). `reg` decodes one or two cells per address and
size (wider cell counts give no entry). Lookups are linear walks of the structure block
(`find_path` walks each level's children, `by_phandle` the whole tree): boot-time code,
not a hot path. `each_node` recurses once per level, so its stack is bounded by
`max_depth`; `parent`, `cpu_reg`, `dma_address` and `interrupt_parent` hold the nodes of a
path, 2 KiB for 32 levels on a 64-bit target. No coroutines.

## Known hazards

- Reserved memory is only listed: a caller leaves the reserved regions out itself, those
  of `reservation(i)` and the `reg` of each child of `/reserved-memory` (a child with only
  a `size` asks for memory, and reserves none yet). `platforms/aarch64-kernel`
  does; the UEFI platform takes RAM from the UEFI memory map, which already excludes them.
- A sound tree can hold wrong numbers. `parse` checks the form; whether an address exists
  or a bank is there is the caller's to doubt.
- `clock_rate` answers only where the tree says the rate: for fixed clocks, and through
  dividers and gates whose binding fixes what they do. Behind a clock controller there is
  no answer, and a driver that goes on with a default runs at a wrong speed.
- `dma_address` answers for one byte: the end of a buffer may lie outside the range, or in
  another one.
- A nexus is followed for one level: behind a map whose parent is itself a nexus,
  `interrupt` gives no answer, and `map_interrupt` gives the second nexus (none on the
  machines here).

## Not supported

- Writing or editing trees, overlays, aliases in `find_path` (`resolve` takes them), and
  version 1 to 15 blobs.
- `status`: `each_node` and `each_compatible` give disabled devices too.

## Verification

- `tests/devicetree_test.cpp`: a virt-like tree (paths, compatible lists, `reg` with the
  parent's cells and the defaults, phandles, walks stopped early); QEMU's own `virt` tree
  and trees of its raspi3b, raspi4b and zcu102 (the fuzz seeds): translation, interrupts,
  clocks, `dma-ranges` on two levels; `interrupt-map`; the reservation block; each
  malformed blob refused with its reason, at 32 and 33 levels; unterminated strings.
- `tests/devicetree_references_test.cpp`: `interrupts-extended` on a tree shaped like
  QEMU's RISC-V `virt`, a nexus on one shaped like Linux's vexpress, lists that are cut or
  lead nowhere; the clocks of a raspi3b with its clock manager. Mutations:
  `tests/mutations.json`.
- `devicetree_fuzz`: every accessor over every node of whatever `parse` accepts.
- The examples' output, line for line.

## Benchmarks

2026-12-09, Intel Core i7-4810MQ (2.8 GHz, not pinned), clang 20 optimized (linux-clang),
median of 5 per run, fastest of 3 runs, under the machine lock at a load average of 1.0
to 1.2 (`devicetree_bench`):

| Benchmark | ns/op |
|---|---|
| parse (validate) a virt-like tree | 345.7 |
| boot lookups (memory, stdout-path, GIC, timer) | 2613.4 |
