# libraries/platform and hal: agent-workability notes

Checkout: `/home/cory/.worktrees/vtr/agent-workability` at 730e3108. Read-only; nothing built or run.
Paths below are relative to the checkout.

## Coverage

Read in full:
- `hal/README.md`, `libraries/README.md`
- usb: `README.md`, `usb.hpp`, `host.hpp`, `controller.hpp`, `enumerate.hpp`
- `libraries/platform/regs/include/vtr/regs/regs.hpp`
- bcm2835: `README.md`, `mailbox.hpp`, `intc.hpp`
- x86_64: `x86_64.hpp`
- uring: `ring.hpp`
- ti: `tmp117.hpp`, `dac8830.hpp`
- xhci: `README.md`
- virtio: `transport.hpp`

Read in part:
- xhci `xhci.hpp` (lines 1-520, 855-1060 of 1,719), `sim_xhci.hpp` (head), `xhci_test.cpp` (head, outline)
- dwc2 `dwc2.hpp` (1-330 of 782), `sim_dwc2.hpp` (1-100), `dwc2_test.cpp` (1-95)
- virtio `net.hpp` (1-330, 716-800 of 1,110), `README.md` (head, outline), `sim_device.hpp` (DMA fake)
- usb `hub.hpp` (1-120), `cdc_ecm.hpp` and `lan95xx.hpp` (targeted regions)
- cadence `gem.hpp` (head, 240-282)
- uring `README.md` (1-50), `tap.cpp` (136-210)
- x86_64 `README.md` (1-70), `machine.cpp` (outline), both `console.cpp`
- ti `models.hpp` (1-60), `ti_test.cpp` (1-60 and all case names)
- rp2350 `README.md` (1-60), `i2c.hpp` (head)
- serial-bus, spi, gpio, aarch64 READMEs (first 20 to 40 lines)

Header comment only (everything above `#pragma once`): acpi, devicetree, machine, pci (`pci.hpp`, `topology.hpp`), topology, gpio, i2c, i2s, pwm, serial-bus, spi; arm (`gicv2.hpp`, `pl011.hpp`), cortex_m, e1000 `nic.hpp`, lan95xx, nvme, riscv, sdhci, skyworks, sciosense, uefi, topology-linux, random-linux, allocators-hosted.

Not opened:
- Bodies of nvme, e1000, gem, sdhci, lan95xx, si534x, as6500 beyond greps.
- All of rp2350's sources and models; pci, acpi and devicetree bodies and tests.
- uring `net.cpp`, `ring.cpp` bodies, `uring_test.cpp`; x86_64 `smp.cpp`, `isr.cpp`.
- aarch64, riscv and cortex_m sources; uefi beyond one header comment.
- Benchmarks, fuzz targets, examples and CHANGELOGs everywhere.
- READMEs of acpi, devicetree, machine, pci, regs, topology, i2c, i2s, pwm, arm, cadence, cortex_m, dwc2, e1000, lan95xx, nvme, riscv, sciosense, sdhci, skyworks, ti, uefi and the three small `hal/linux` components were only grepped (section headings, specific terms). This falls short of the brief's "every README" for those components.

## Summary

- File-header comments are the best thing in this slice. Nearly every driver header states the datasheet and revision, init order, interrupt-versus-poll contract, bounded waits and hardware assumptions.
- Register-model headers state what they model, their fault switches, and that the model shares the driver's reading of the spec. An agent can start from one header in most components.
- What degrades is everything between components. Each parallel worker re-derived the same support code:
  - six `host_dma` test fakes with drifting semantics;
  - 75 copies of a `detached_hook` run-loop shim repo-wide;
  - four register-access styles, three of which bypass `regs`' typed fields;
  - two DMA memory-barrier idioms that contradict each other;
  - a forked USB packet-device skeleton (lan95xx from cdc_ecm) where a later fix reached one side only.
- The shared contracts were written for the first implementation and not revised for the second. `usb/host.hpp` describes DWC2 behaviour; what xHCI does differently is recorded only in `hal/xhci`.
- The index READMEs lag. `hal/README.md` has no row for `lan95xx` or `sdhci` and lists existing things as planned.
- There are two overlapping SPI/I2C families: `serial-bus` (synchronous, used by every real driver) and `spi`/`i2c` (asynchronous, used by none yet).
- Review ids (P13BU-12 and the like) are in test names, comments and READMEs: 98 hits in 31 code files.
- The big drivers are single header-only classes of 800 to 1,700 lines. xHCI's endpoint state is 13 booleans with no stated invariant.

## Findings

### 1. Six private `host_dma` test fakes, same name, drifting meaning (high)

Evidence:
- `hal/e1000/tests/sim_nic.hpp:39`
- `hal/cadence/tests/sim_gem.hpp:54`
- `hal/dwc2/tests/sim_dwc2.hpp:51`
- `hal/nvme/tests/sim_controller.hpp:24`
- `hal/xhci/tests/sim_xhci.hpp:58`
- `hal/virtio/tests/sim_device.hpp:30`

Each is `struct host_dma` in its own `testing` namespace. Four are near copies. The drift:
- `capacity` is a limit on concurrently live mappings in five of them (`live >= capacity`), but a countdown of mappings ever made in xhci (`if (capacity > 0) --capacity;`, `sim_xhci.hpp:74-79`).
- dwc2 returns synthetic 32-bit bus addresses; the others return host pointers.
- gem adds `lease_bias` and an `on_map` hook; e1000 adds `static_bias`; xhci has `offset`.
- nvme has no `refuse_static`.

Spread: `rg -n "struct host_dma" hal` gives 6.

Recommendation: one `machine/testing/host_dma.hpp` beside `linear_dma_domain`, carrying the union of the switches. Per-driver models keep only a resolver.

### 2. The run-until-done test loop and its hook are re-typed in every test (medium)

Evidence: `struct hook_t : detached_hook { bool done; }` plus a `run(task<void>)` loop that drives executor, model step and driver poll with a spin bound.
- `hal/dwc2/tests/dwc2_test.cpp:71-93`
- `hal/xhci/tests/fixture.hpp`
- `libraries/platform/usb/tests/sim_bench.hpp`
- `hal/lan95xx`, `e1000`, `cadence`, `nvme`, `sdhci`, `virtio` tests

Spread: `rg -c "struct hook_t : detached_hook"` over the repo gives 75 definitions in 47 files. `gpio_test.cpp` alone has 8 hits of the pattern.

Recommendation: a `vtr/exec/testing/run_until.hpp` (`heap_filler.hpp` already lives there) taking a step callable.

### 3. Four register-access styles; `regs`' typed fields are bypassed by the large drivers (high)

`regs.hpp:16-19` offers `field_list` so that `modify()` cannot clear a W1C bit. In practice:

| Style | Where |
|---|---|
| A. Typed `reg` plus typed `field` | `hal/arm/pl011.hpp` (11 fields), `rp2350/clocks.hpp` (19), `bcm2835/aux_uart.hpp`, the cmsdk drivers |
| B. Typed `reg`, then `.raw()` with hand-written `bits::` masks | dwc2 (16 `.raw()`), sdhci (18), gem (13), e1000 `nic.hpp` (11) |
| C. No `regs::reg`: offset constants plus private helpers on `r_.bus()` | xhci `rd`/`wr`/`wr64` (`xhci.hpp:487-497`), bcm2835 `r32`/`w32` (`intc.hpp:177-182`), gicv2 `w32`, virtio `pci_transport` `w32` |
| D. A private concept instead of `regs::bus` | `nvme::registers` with `read32`/`write32` (`nvme.hpp:91-100`) |

In style B, dwc2 declares `hprt0` as plain `rw` with the comment "mixed: w1c change bits" and keeps a manual `hprt0_w1c` mask (`dwc2.hpp:95`, `:126-129`). That is the hazard `field_list` exists to remove.

Commands: `rg -c "regs::reg<" hal`, `rg -c "\.raw\(\)" hal`.

Recommendation: decide and write down the rule. For example: fixed-offset registers are typed `reg`s, mixed-access registers must list fields, arrays use one named `regs::array` helper. Add that helper, so that `rd`/`wr`/`r32`/`w32` are not reinvented.

### 4. Two contradictory DMA-ordering idioms (high; a correctness trap for the next driver)

- `hal/cadence/include/vtr/cadence/gem.hpp:240-282` argues that on AArch64 "a C++ fence (dmb ish) does not order for" a bus-master device. It defines private `detail::dma_wmb`, `dma_rmb` and `dma_mb` with `dmb osh*` inline assembly.
- These use `std::atomic_thread_fence` for the same job:
  - `hal/xhci/include/vtr/xhci/xhci.hpp:274` (xHCI targets the Pi 4, Pi 5 and QEMU virt, all AArch64)
  - `hal/e1000/include/vtr/e1000/nic.hpp:369`, `:589`, `:615`
  - `hal/nvme/include/vtr/nvme/nvme.hpp:506`, `:622`
  - `hal/virtio/include/vtr/virtio/virtqueue.hpp:85-149`
- `xhci.hpp:66-67` cites "a fence ... as hal/nvme does".
- `regs.hpp:22-23` says "Barriers are the bus's policy: hal/ supplies the instructions", which neither idiom follows.

Verified: the code and comments are as quoted. Not verified: which idiom is right for the QEMU and KVM devices.

Recommendation: move `dma_wmb`, `dma_rmb` and `dma_mb` into `machine` (the HAL backend supplies them), use them in every ring driver, and keep gem's rationale there once.

### 5. `usb/host.hpp` is DWC2's contract; xHCI's divergences live only in `hal/xhci` (high)

`libraries/platform/usb/include/vtr/usb/host.hpp:1-41` is the contract "every class driver is written against". Where the second implementation departs from it:

| Contract (`host.hpp`) | xHCI |
|---|---|
| "the controller updates `toggle`" (`:8`) | "The pipe's `toggle` is not used" (`xhci.hpp:27`) |
| `timed_out`: "an interrupt endpoint answered NAK" (`:25`) | never returned (`hal/xhci/README.md:80-81`) |
| IN transfers "capped at ... (DWC2: 1023 packets)" (`:18`) | cap is 1 MiB |
| `set_port_reset(on)` under `root_hub` (`:125-128`) | "`off` does nothing" (`xhci.hpp:327-332`) |

The header's opening names only `hal/dwc2` as an implementer (`:2-3`).

xHCI also interprets the control traffic the core sends: SET_ADDRESS, SET_CONFIGURATION, SET_INTERFACE, CLEAR_FEATURE(ENDPOINT_HALT), GET_DESCRIPTOR(hub) and SET_FEATURE(PORT_RESET) to a hub (`xhci.hpp:8-27`). An agent changing the request sequence in `enumerate.hpp` or `hub.hpp` cannot see this from the usb library. `rg -i "xhci|snoop|Address Device" libraries/platform/usb/include` returns two incidental lines.

The capability flag `translates_transactions` is defined in `hub.hpp:46-49`, not with the concept.

Recommendation:
- Rewrite `host.hpp`'s contract as "all controllers" plus a "controller-specific" list.
- State there that a controller may act on standard requests, and name which ones.
- Move `translates_transactions` beside the concept.
- Rule: a second implementation of a concept updates the concept's header in the same commit.

### 6. lan95xx is a fork of `ecm_device`'s skeleton, and a fix reached one side only (high)

Evidence:
- `struct tx_slot` at `cdc_ecm.hpp:613` and `lan95xx.hpp:760`.
- Identical comment text at `cdc_ecm.hpp:733` and `lan95xx.hpp:830` ("back where link_changed() last left it: the outage still reported"), and at `:758` and `:1006`.
- Shared members: `discarding_`, `bounced_`, `receive_room`, `detach`, `link_changed`.

Drift: the ECM transmit deadline (`tx_limit`, `tx_timeouts`, a deadline per slot, README "review P13BU-12") is absent from lan95xx. `rg -i "deadline|tx_limit|timeout" hal/lan95xx/README.md hal/lan95xx/include` returns nothing.

Verified: the absence. Suspected: that this is an unintended gap and not a decision.

Recommendation: extract the USB bulk packet-device core (slots, deadline, discard, detach/start, link bounce) into `usb/`, with framing as a policy. Until then, each file carries a comment naming its twin.

### 7. The same virtio_net_hdr builder exists twice (medium)

`hal/linux/uring/src/tap.cpp:138-208` (`vnet::` constants, `mark_checksum`, `gso_header`) and `hal/virtio/include/vtr/virtio/net.hpp:116-121`, `:728-797` are the same parser of Ethernet/IP/TCP headers, with different byte helpers. The comment at `tap.cpp:197` says "the same frames are taken on every segmenting device": an invariant held only by copying.

Recommendation: one `io` or `ethernet` helper (`offload_header.hpp`) used by both.

### 8. Index READMEs do not lead to the component for a device (medium)

- `hal/README.md` has no table row for `lan95xx` or `sdhci`. The check was a loop over `hal/*/` against `` ^\| `<name>/` ``. `lan95xx` appears only inside a "Planned" row (line 55).
- The "Planned" table lists `rp2350/` (phases 8, 14), `sd` (14) and `ethernet` physical NICs (14). `hal/rp2350`, `hal/sdhci`, `hal/e1000` and `hal/cadence` exist.
- `libraries/README.md` "Planned libraries" is mostly existing libraries. Its opening sentence, "Directories exist today only for a few early libraries that have a stub README", is stale.
- "Which component has the SPI driver?" has three answers: `serial-bus`, `spi`, and `hal/rp2350/spi.hpp`. No index says which.
- `hal/bcm2835/README.md:71,76` points to `hal/aarch64` for the PL011 and the GIC. They are in `hal/arm`.

Recommendation:
- Generate the `hal/README.md` table from each component's CMake kind and the first line of its README, or lint that every `hal/*/` has a row.
- Add a device-to-component index (PL011, GICv2, mini UART, DWC2, LAN9514, SDHCI and so on).
- Delete the "Planned" rows that exist.

### 9. Two SPI/I2C abstraction families, with the newer one unused (medium)

- `libraries/platform/serial-bus` (synchronous, decision 0036) is what `hal/ti`, `hal/sciosense`, `hal/skyworks`, `hal/rp2350` and `platforms/rp2350-gpsdo-hat` include.
- `libraries/platform/spi` and `i2c` (asynchronous, decision 0088) are included by nothing outside themselves and `tests/freestanding/link_probe.cpp`.
- No `hal/` or `platforms/` file includes `vtr/gpio`, `vtr/pwm` or `vtr/i2s`. `hal/rp2350` has its own `gpio<GB>` and `pad_config` (`rp2350/gpio.hpp`), which collides by name with `gpio::pad_config`.

Their READMEs do say the two families coexist (`spi/README.md:11-13`). Nothing says which a new sensor driver must use.

Recommendation: one paragraph in `libraries/README.md` and in the `new-library` skill giving the rule, for example "a device driver that blocks on a bus uses serial-bus until 13f lands controllers".

### 10. Review ids and plan ids as names (medium)

- Test names: 26 `TEST_CASE`s carry a review id. `recovery_test.cpp` has 10, `dwc2_test.cpp` 9, `usb_test.cpp` 6, `rp2350/dma_test.cpp` 1. Example: `"usb: review P13BU-1 a device failing enumeration..."` at `usb_test.cpp:907`.
- Code comments: 98 hits in 31 `.hpp`/`.cpp` files, by `rg -c "P1[0-9][A-Z]*-[A-Z]?[0-9]+|review P|finding P"`. Examples: `mailbox.hpp:64` "(P13B-9)", `intc.hpp:64`, `net.hpp:83-84`, `regs.hpp:271` "M3 review M3A-11".
- READMEs: 63 hits in 21 files. `libraries/platform/usb/README.md:226-254` is a 30-line ledger keyed by review id.
- Phase numbers: 21 hits in 12 code files. Dates: 8 in 7.

The ids resolve only by opening `plan/reviews/`. The mutation ledger also makes `usb/README.md` 260 lines, where the first 50 would orient.

Recommendation: the sentence stays and the id goes. Mutation and review ledgers move to `plan/reviews` or a `VERIFICATION.md`. A lint on `TEST_CASE("...P\d+[A-Z]*-")`.

### 11. Header-only drivers of 800 to 1,700 lines with flag-set state machines (medium)

14 public headers exceed 500 lines: `xhci.hpp` 1,719; `net.hpp` 1,110; `lan95xx.hpp` 1,009; `gem.hpp` 979; `nvme.hpp` 933; `dwc2.hpp` 782.

In xhci:
- `endpoint_state` (`xhci.hpp:408-425`) has 13 booleans: `queued`, `done`, `mapped`, `in`, `need_stop`, `need_reset`, `reset_tsp`, `need_dequeue`, `need_hub`, `need_deconfigure`, `need_address`, `short_seen`, `cmd_busy`.
- The legal combinations and their priority exist only as the order of `if`s in `service()` (`:858-907`) and `command_for()` (`:948-1055`, 108 lines).
- `issue(trb, type, slot, dci, variant)` and `begin_input(s, drop, add)` are called with bare `0, 1, 2, 3` masks (`:974`, `:1017`, `:1027`).

Recommendation: a short invariant block above `endpoint_state` (which flags may be set together, which command clears which). Named constants for the input-context add flags. Split `xhci.hpp` into `host.hpp` and private `detail/*.hpp` by section; the `// ---` section banners already mark the seams.

### 12. Register models live in `tests/` but are load-bearing for other components (medium)

- `platforms/rpi-3b/CMakeLists.txt:99` adds `hal/sdhci/tests` to an include path.
- `platforms/rp2350-gpsdo-hat/CMakeLists.txt:22` adds `hal/sciosense/tests` and `hal/ti/tests`.
- `hal/rp2350/tests/uart_test.cpp` includes `"../../arm/tests/pl011_model.hpp"`.
- `keyboard_model` is defined twice: `libraries/platform/usb/tests/hid_test.cpp:28` and `hal/xhci/tests/xhci_test.cpp:591`.

Meanwhile usb, pci, gpio, spi, i2c, i2s and pwm ship doubles under `include/vtr/<n>/testing/` or `sim.hpp`.

Names vary: `sim_<dev>.hpp`, `<part>_model.hpp`, `models.hpp`, `model_bus.hpp`. Option structs vary: `sim_options` (dwc2, xhci, sdhci, nvme), `sim_gem_options`, `model_options`, `options`.

Recommendation: a model used outside its component moves to `include/vtr/<n>/testing/<dev>_model.hpp`. One naming rule: `<dev>_model` with `<dev>_model::options`.

### 13. Small dead or magic items found while sampling (low)

- `hal/ti/include/vtr/ti/tmp117.hpp:44` declares `cfg::eeprom_busy = 1u << 12`. It is used nowhere. `wait_eeprom` polls the unlock register with a literal `1u << 14` (`:237`).
- NET feature bits are split between `virtio/transport.hpp:19-25` (`feature::net_*`, in the transport concept's header) and `virtio/net.hpp:124-127` (`net_feature::ctrl_vq`, `mq`).
- `max_polls = 100000` is defined four times under the same name (`arm/pl011.hpp`, `riscv/ns16550.hpp`, `cortex_m/cmsdk_uart.hpp`, `rp2350/rp2350.hpp`), plus `uart_max_polls`, `aux_uart_max_polls` and `rng_max_polls`.
- `console_hold` is copied verbatim between `hal/x86_64/src/console.cpp:28-55` and `hal/aarch64/src/console.cpp:25-52`. Only the pause instruction differs.

## Wrong or stale comments and docs

| path:line | says | code does |
|---|---|---|
| `libraries/platform/usb/include/vtr/usb/host.hpp:117` | "root_port in enumerate.hpp holds reset for 50 ms" | The function is `reset_root_port` (`enumerate.hpp:65`). `root_port` is an xHCI method. |
| `libraries/platform/usb/include/vtr/usb/host.hpp:2-3,8,18,25` | Implementers are dwc2 and the simulator; the controller updates `toggle`; NAK gives `timed_out` | xHCI also implements it, ignores `toggle` and never returns `timed_out` (finding 5). |
| `hal/x86_64/include/vtr/x86_64/x86_64.hpp:4` | "It runs on one core" | `start_cores`, `interrupt_apic` and `this_core` are in the same header (`:123-148`). |
| `hal/bcm2835/README.md:72` | Not supported: "the BCM2836 mailboxes as an inter-core doorbell (single core)" | `local_intc::send`, `mailbox`, `clear` exist (`intc.hpp:155-167`) and `platforms/aarch64-kernel/src/board.cpp:94-96` uses them as the doorbell. |
| `hal/bcm2835/README.md:71,76` | The PL011 and the GIC are `hal/aarch64`'s | The drivers are in `hal/arm` (`pl011.hpp`, `gicv2.hpp`); `hal/aarch64/README.md` says so itself. |
| `hal/bcm2835/README.md` (intc bullet) | "72 lines" | `armctrl_lines = 96`, line numbers 0 to 95 (`intc.hpp:36`). 72 are populated; the number space is 96. |
| `libraries/platform/serial-bus/README.md:5` | target `vtr::serial_bus` | CMake name is `serial-bus` (`serial-bus/CMakeLists.txt:7`; `hal/ti/CMakeLists.txt:8` `DEPS serial-bus`). |
| `libraries/platform/machine/include/vtr/machine/machine.hpp:3-4` | "this README lists them all" | It is a header; the sentence was pasted from the README. |
| `hal/README.md:46-58` | `rp2350/`, `sd`, `ethernet` are planned | `hal/rp2350`, `hal/sdhci`, `hal/e1000`, `hal/cadence` exist; `lan95xx` and `sdhci` have no row. |
| `libraries/README.md` "Planned libraries" intro | "Directories exist today only for a few early libraries" | Most rows exist. |
| `libraries/platform/regs/include/vtr/regs/regs.hpp:22-23` | "Barriers are the bus's policy: hal/ supplies the instructions" | Ring drivers issue their own fences or `dmb` (finding 4). |

Checked and found accurate:
- `hal/xhci/README.md` "50 cases": 29 + 21.
- `host.hpp` "DWC2: 1023 packets" against `dwc2::max_packets`.
- `usb/README.md` "make one `usb_test`" against the CMake file.
- `rp2350/i2c.hpp:2` "(serial.hpp)": the file exists.
- xhci's `command_limit`, `reset_limit` and `halt_limit` against the README.

## Public-API comment coverage

Estimates from reading. For the large headers a crude script counted function definitions with a `//` line directly above; it undercounts one-line accessors.

| Component | Has a "what" comment | Of those, usable without reading the body | Basis |
|---|---|---|---|
| usb (`usb.hpp`, `host.hpp`, `enumerate.hpp`, `controller.hpp`, `hub.hpp` head) | about 85% | about 90% | Errors, buffer sizing, lifetimes and spec clauses are stated. `transfer`'s controller-owned fields (`stage`, `requested`) have one line for all. |
| xhci | public 9 of 10; private 25 of 57 | public about 90%; private about 50% | The 67-line file header carries the design. Private state-machine helpers need the body. |
| dwc2 | public 4 of 7; private 11 of 20 | about 85% | Strong file header. Register bit names have no manual section numbers. |
| virtio `net.hpp` | public 7 of 27 by script, mostly accessors; substantive API about 80% | about 85% | `init`, memory sizing and config fields are well specified. |
| bcm2835 | about 80% | about 95% | `mailbox::call` and `system_timer::arm` state their failure modes exactly. |
| x86_64 `x86_64.hpp` | about 95% | about 95% | Preconditions (interrupts off, call order for `start_cores` against `map_mmio`) are stated. |
| uring `ring.hpp` | about 85% | about 85% | The `*_ops` policy structs partly rely on `slot_awaiter` knowledge. |
| ti | about 80% | about 95% | The header's operation table plus datasheet tables. |

## Inconsistencies between components

| Job | Variants (examples) | Suggested standard |
|---|---|---|
| Register access | Typed fields (pl011, `rp2350/clocks`); typed reg with `.raw()` and `bits::` (dwc2, sdhci, gem, e1000); offsets with `rd`/`wr` or `r32`/`w32` (xhci, `bcm2835/intc`, gicv2, virtio pci); own concept (nvme `read32`/`write32`) | Typed `reg`; `field_list` for mixed-access registers; one shared helper for arrays; everything over `regs::bus`. |
| DMA ordering | `dmb osh*` helpers (gem); `atomic_thread_fence` (xhci, nvme, e1000, virtio) | `machine::dma_wmb`, `dma_rmb`, `dma_mb` supplied by the backend. |
| Bounded waits | Poll counts (`reset_polls`, `max_polls`, `mailbox_max_polls`); clock durations (xhci `reset_limit`, sdhci); clock with a poll cap (xhci `wait`); `delay::wait_us` counts (sensors) | Clock duration with a poll cap where a clock exists (xhci's `wait`), `*_polls` only in pre-clock code. Each constant states its time basis, as `mailbox.hpp:38-40` does. |
| Stats | `host_stats` (dwc2, xhci, sdhci); `net_stats`, `blk_stats`, `nic_stats`, `gem_stats`, `device_stats`, `ring_stats`; bare `stats` (nvme); `port_counters` (pl011_stream); per-counter accessors `timeouts()`, `foreign()`, `failures()` (ti, bcm2835, uarts) | `<thing>_stats` struct returned by `stats()`. |
| Config | `net_config`, `nic_config`, `gem_config`; bare `config` (nvme, ti, as6500, plic); `options` (sdhci, si534x); `*_options` (uring) | `<thing>_config` for the driver; `options` only for test models. |
| Init errors | `init_error` (dwc2, xhci, e1000, sdhci, nvme, virtio net); `blk_init_error`, `gem_init_error`; `mailbox_error`, `property_error`. `rp2350::dma_error` collides in meaning with `machine::dma_error`. | `init_error` in the component namespace with shared member names (`no_device`, `unsupported`, `reset_timeout`, `no_memory`). dwc2 and xhci already agree. |
| Test doubles | `tests/sim_*.hpp`, `tests/*_model.hpp`, `tests/models.hpp`, `include/.../testing/*.hpp`, `include/.../sim.hpp` | Finding 12. |
| README sections | Core set in 36 of 36 (Verification, Not supported, Known hazards). `## Files` in 21, absent in 15 (acpi, devicetree, machine, regs, topology, aarch64, arm, bcm2835, e1000, nvme, virtio, the four `hal/linux`). `## Public API` or `## API` in 4. Ownership headings in 4 spellings. | `## Files` everywhere; one ownership heading. |
| Feature bits (virtio) | `feature::net_*` in `transport.hpp`; `net_feature::` in `net.hpp` | Device feature bits live in the device header. |

## Duplicated helpers

| Helper | Copies |
|---|---|
| `host_dma` test DMA domain | `hal/e1000/tests/sim_nic.hpp:39`, `hal/cadence/tests/sim_gem.hpp:54`, `hal/dwc2/tests/sim_dwc2.hpp:51`, `hal/nvme/tests/sim_controller.hpp:24`, `hal/xhci/tests/sim_xhci.hpp:58`, `hal/virtio/tests/sim_device.hpp:30` |
| `hook_t : detached_hook` and the `run(task)` loop | 75 definitions in 47 files repo-wide, e.g. `hal/dwc2/tests/dwc2_test.cpp:71`, `hal/xhci/tests/fixture.hpp`, `libraries/platform/usb/tests/sim_bench.hpp` |
| virtio_net_hdr `mark_checksum` and `gso_header` | `hal/linux/uring/src/tap.cpp:154-208`, `hal/virtio/include/vtr/virtio/net.hpp:728-797` |
| USB packet-device skeleton (tx slots, discard, link bounce, detach) | `libraries/platform/usb/include/vtr/usb/cdc_ecm.hpp:613`, `:733`, `:758`; `hal/lan95xx/include/vtr/lan95xx/lan95xx.hpp:760`, `:830`, `:1006` |
| `console_hold` multi-core console lock | `hal/x86_64/src/console.cpp:28-55`, `hal/aarch64/src/console.cpp:25-52` |
| `keyboard_model` (HID boot keyboard function) | `libraries/platform/usb/tests/hid_test.cpp:28`, `hal/xhci/tests/xhci_test.cpp:591` |
| Raw 32-bit bus helpers | `xhci.hpp:487-497` (`rd`/`wr`/`wr64`), `bcm2835/intc.hpp:177-182` (`r32`/`w32`), `arm/gicv2.hpp` (`w32`), `virtio/pci_transport.hpp` (`w32`), `nvme.hpp:552-557` (64-bit split) |
| `max_polls = 100000` | `arm/pl011.hpp`, `riscv/ns16550.hpp`, `cortex_m/cmsdk_uart.hpp`, `rp2350/rp2350.hpp` |

## Good exemplars

- `hal/xhci/include/vtr/xhci/xhci.hpp:1-67`. One header comment gives the mapping of the core's model onto the controller, transfer rules, error mapping, cancellation, interrupt context, bounded waits and a "Hardware assumptions" paragraph. This should be the template for a driver header.
- `hal/dwc2/tests/sim_dwc2.hpp:1-31` and `hal/xhci/tests/sim_xhci.hpp:1-38`. Each model header lists every modelled side effect and every fault switch. Each says "the model encodes the same reading of the specification as the driver" and names the independent check (QEMU). `hal/xhci/README.md:87-90` lists what QEMU does not model.
- `hal/ti/include/vtr/ti/tmp117.hpp:1-19` and `hal/skyworks/include/vtr/skyworks/si534x.hpp:1-14`. Datasheet id and revision, an operation table with the required order, and the registers the driver never writes. `hal/rp2350/README.md:5-7` pins the datasheet release for all section numbers.
- `libraries/platform/usb/include/vtr/usb/host.hpp:10-41` and `enumerate.hpp:108-114`. Buffer sizing, who owns the lease, every error's meaning, "never completes inline". Finding 5 is that this needs upkeep, not that it is weak.
- `static_assert(Dma::coherent, ...)` in every ring driver (`xhci.hpp:177`, `nvme.hpp:278`, `gem.hpp:357`, `nic.hpp:196`, `net.hpp:157`, `blk.hpp:105`). A hardware assumption that fails to compile, not a comment.
- `hal/ti/tests/ti_test.cpp:55-329`. Every `TEST_CASE` name is the behaviour ("tmp117: an EEPROM that never finishes loading is not_ready, after a bounded wait"). `hal/dwc2/tests/dwc2_test.cpp:44-58`: the fixture destructor asserts no model violation, no register fault and no leaked mapping for every case.
- Symmetric machine backends. x86_64 and aarch64 share file names (`machine.cpp`, `smp.cpp`, `console.cpp`, `core_setup.hpp`) and API names (`identity_dma`, `serial_console`, `idle_source`, `msi_for_line`, `self_interrupt`). `x86_64.hpp` checks each against a `machine::` concept with a `static_assert` beside the type.

## Suggested rules or checks

1. `new-library` skill, a "driver" section:
   - the register style (finding 3);
   - barriers only through `machine::dma_*`;
   - bounded-wait form;
   - the names `init_error`, `<thing>_config`, `<thing>_stats` with `stats()`;
   - the model named `<dev>_model` with a header that lists what is modelled, the faults, and the independent check;
   - DMA fake from `machine/testing/host_dma.hpp`;
   - run loop from `exec/testing`.
2. CLAUDE.md rule: "A second implementation of a concept revises the concept's header contract in the same commit; controller-specific behaviour is listed there, not only in the implementation."
3. CLAUDE.md rule: "Before writing a test fake, `tools/check.py list` or `rg` for an existing one; a fake used by two components moves to `include/vtr/<n>/testing/`." Lint: no `target_include_directories(... hal/*/tests)` and no `#include "../../*/tests/` outside the owning component.
4. Lint: review, finding and phase ids are not allowed in `TEST_CASE` names or code comments (`P\d+[A-Z]*-[A-Z]?\d+`, `M\d[A-Z]-\d+`). They belong in `plan/`.
5. Check: every directory under `hal/` and every library has a row in its index README, and "Planned" tables contain no existing directory. Add a device-to-component index to `hal/README.md`.
6. Check: every component README has `## Files`. A soft cap on README length (move mutation ledgers out); warn when a public header exceeds about 800 lines.
7. Forked code carries a twin marker (`// Twin: <path>; change both`) until extracted. A grep-based check lists twins touched alone in a commit.
8. A duplicate-definition report in the outer tier: the same struct or function name with a similar body in two or more `tests/` directories (`host_dma`, `hook_t`, `keyboard_model` would all have been caught).
