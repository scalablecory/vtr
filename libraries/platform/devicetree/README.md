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
- What the board is, a question each: its memory, the part of it that is free, its
  processors, its console.
- Nodes by path, by alias, by `compatible`, by phandle, or all of them in order; those in
  use only, or every one.
- Properties as cells, 64-bit numbers, strings and string lists; `reg`, `ranges` and
  `dma-ranges` decoded with the cell counts that apply.
- A device's registers as the CPU sees them, through every bus's `ranges`, and memory as
  a DMA master at a node sees it.
- A device's interrupts, from `interrupts-extended` or `interrupts` and through an
  `interrupt-map`; its clocks, and their rates where the tree says them.
- The memory reservation block.

API: `vtr/devicetree/devicetree.hpp`, which includes the other headers (see Files).

- `blob::parse(bytes)` and `blob::at(address, limit)` return a `blob` or an `error`;
  `describe(error)` says it in words.
- The board: `memory()`, `usable_memory(also)` (a `memory_pieces`, or a `memory_error`),
  `cpus(out)`, `console()`; `where()`, the tree's own place.
- Nodes for a `for` loop: `blob::nodes()`, `blob::compatible(name)`, `node::children()`.
  They leave out a node that is not in use (its `status` is neither `okay` nor `ok`) and
  all below it, unless they get `every`. The older calls with a function, `each_node`,
  `each_compatible` and `each_child`, always give every node.
- `blob`: `root`, `find_path("/cpus/cpu@0")` (a component without a unit address matches
  the first sibling with one), `resolve` (a path or an alias, up to a `stdout-path`'s
  options), `by_phandle`, `parent`, `lineage`; `cpu_reg(n, i)`, `dma_address(n, phys)` and
  `dma_address(n, phys, size)`, `interrupt(n, i)`, `interrupt_parent(n)`,
  `map_interrupt(nexus, unit, irq)` (Devicetree Specification 2.4.3), `clock(n, i)`,
  `clock_rate(n, i)`, `reservation(i)`.
- `node`: `name`, `text(name)`, `in_use`, `find`, `each_property`, `compatible`, `reg(i)`
  (2 address cells and 1 size cell when the parent says none), `range(i)` and
  `dma_range(i)` (a PCI phys.hi kept apart), `phandle`, the cell counts.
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

## Files

- `include/vtr/devicetree/devicetree.hpp`: `blob`; includes the rest.
- `include/vtr/devicetree/node.hpp`: `node`, `property`, `reg_entry`, `range_entry`,
  `selection` and `every`, `max_depth`.
- `include/vtr/devicetree/node_range.hpp`: `node_range`, what the loops go through.
- `include/vtr/devicetree/board.hpp`: `memory`, `memory_range`, `memory_pieces`,
  `memory_error`, `cpu`, `cpu_state`, `cpu_list`, `console_port`.
- `include/vtr/devicetree/error.hpp`: `error` and `describe`.
- `include/vtr/devicetree/detail/board_impl.hpp`: the bodies of the questions about the
  board; `include/vtr/devicetree/detail/references_impl.hpp`: of those about interrupts
  and clocks.

## Ownership, cancellation, allocation

Nothing is allocated or copied: `blob`, `node`, `property` and the ranges are small values
holding spans into the bytes given to `parse`, which must outlive them. Nothing throws,
blocks or is cancellable. The walks are `noexcept`, the caller's function included: an
exception out of it terminates.

## Limits and frames

Nesting at most 32 levels (`max_depth`). `reg` decodes one or two cells per address and
size (wider cell counts give no entry). Lookups are linear walks of the structure block
(`find_path` walks each level's children, `by_phandle` the whole tree): boot-time code,
not a hot path. `each_node` recurses once per level, so its stack is bounded by
`max_depth`; `parent`, `cpu_reg`, `dma_address` and `interrupt_parent` hold the nodes of a
path, 2 KiB for 32 levels on a 64-bit target. A loop over nodes keeps two counts for each
level instead, and reads the tree once. No coroutines.

`usable_memory<Room>` has room for `Room` pieces (64 unless told otherwise, 1 KiB in its
result) and for as many windows of `/reserved-memory` (2 KiB more on the stack). It
refuses a tree that needs more, `too_many`. So a tree full of reservations costs at most
two times `Room` looks for each of them, not the square of their number. `cpus` looks
through the caller's array for each processor.

## Known hazards

- `usable_memory` knows only what the tree says. The program's own image, its stack and
  the tree itself (`where()`) are the caller's to name; under UEFI the memory map is the
  authority, not the tree. A child of `/reserved-memory` with only a `size` asks for
  memory and reserves none yet: a program that serves such requests does so itself.
- `blob::at` cannot check that `limit` bytes can be read at the address.
- A sound tree can hold wrong numbers. `parse` checks the form; whether an address exists
  or a bank is there is the caller's to doubt.
- `clock_rate` answers only where the tree says the rate: for fixed clocks, and through
  dividers and gates whose binding fixes what they do. Behind a clock controller there is
  no answer, and a driver that goes on with a default runs at a wrong speed.
- `dma_address` without a size answers for one byte: the end of a buffer may lie outside
  the range, or in another one.
- Not every processor that `cpus` gives as `in_use` runs: on Arm the ones that wait for
  their `method` have the same `status` as the one that boots.
- A nexus is followed for one level: behind a map whose parent is itself a nexus,
  `interrupt` gives no answer, and `map_interrupt` gives the second nexus (none on the
  machines here).

## Not supported

- Writing or editing trees, overlays, aliases in `find_path` (`resolve` takes them), and
  version 1 to 15 blobs.
- Memory nodes below another node than the root, and hot-plugged memory.

## Verification

- `tests/devicetree_test.cpp`: paths, `compatible` lists, `reg`, phandles; QEMU's own
  `virt` tree and trees of its raspi3b, raspi4b and zcu102 (the fuzz seeds): translation,
  interrupts, clocks, `dma-ranges` on two levels; `interrupt-map`; each malformed blob
  refused with its reason, at 32 and 33 levels.
- `tests/devicetree_references_test.cpp`: `interrupts-extended` and nexuses on trees
  shaped like QEMU's RISC-V `virt` and Linux's vexpress; a raspi3b's clocks.
- `tests/devicetree_board_test.cpp`: loops and nodes that are not in use; free memory
  against a map of each byte on 2000 small boards, at the last address, and with 16 MiB of
  reservations, the steps counted; processors, console, buffers. Mutations:
  `tests/mutations.json`.
- `devicetree_fuzz`: every accessor over every node of whatever `parse` accepts, and that
  the answers about the board agree with each other.
- The examples' output, line for line.

## Benchmarks

2026-12-09, Intel Core i7-4810MQ (2.8 GHz, not pinned), clang 20 optimized (linux-clang),
median of 5 per run, fastest of 3 runs, under the machine lock at a load average of 1.0
to 1.2 (`devicetree_bench`):

| Benchmark | ns/op |
|---|---|
| parse (validate) a virt-like tree | 345.7 |
| boot lookups (memory, stdout-path, GIC, timer) | 2613.4 |
