# Changelog: nvme

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `describe` of an `init_error` and of a `namespace_error`: why the drive does not start,
  in words for the person who runs the program. `config::valid()`.
- The simulated drive is public, for a program's own tests:
  `vtr/nvme/testing/sim_controller.hpp`.
- [A usage guide](USAGE.md), with an example for each task that a test runs, and one that
  boots on two emulated drives (`guides_nvme_qemu`). Its game writes only to a block with
  the game's mark, and the guide says what a read costs in frames.
- Fixed: a program that `shutdown()` or `check_device()` woke and that called `init` at
  once had its new start undone by the rest of the stop. The driver's state is final before
  the first request is told.
- Hazard named: "Old and odd controllers".
- Fixed: `init` waited for an admin command for milliseconds, not for the seconds that
  `config::admin_polls` stands for, and could refuse a slow drive. Each poll now reads a
  register. A controller that goes away meanwhile is `absent`; it was `controller_fatal`.
- Fixed: a refused `pci_registers::probe` kept the first controller's registers. A probe
  while a driver runs on them panics. Breaking: `probe` is `[[nodiscard]]`.
- Fixed: a read into a lease that holds bytes already is mapped both ways. A domain with
  bounce buffers lost those bytes.
- The bodies of the parsers, of `device` and of `pci_registers::probe` move to
  `detail/nvme_impl.hpp` (a pure move); with the room, `nvme.hpp`'s comment says again
  what `device`'s operations throw.
- 13j E8 Block devices (decision 0096): `device` throws its failures
  (`io::block_failures`); Namespace Is Write Protected and a write to a write-protected
  namespace are `state_conflict` (`read_only`), were `unsupported`. `legacy.hpp`'s
  `legacy::device` keeps the old form. The fuzzer and the example catch the documented
  kinds.
- DMA ordering through `hal/barrier` (decision 0095): the C++ fences (`dmb ish*` on
  AArch64) become outer-shareable `dma_wmb`/`dma_rmb`; the zeroed queues before CC.EN,
  and the entries read before the completion head doorbell and a read buffer before its
  resubmission, are now ordered. The model checks a `dma_wmb` before each submission
  doorbell.
- New (decision 0051): `nvme::device`, an `io::block_device` and `io::event_source` for
  one namespace of an NVMe controller over one polled I/O queue pair (Read, Write with
  FUA, Flush, PRP lists), generic over `nvme::registers` and a DMA domain;
  `nvme::pci_registers` (BAR0 of a PCI NVMe function); the identify parsers and the
  completion decoder, fuzzed by `nvme_fuzz`. Passes the block contract against the
  simulated controller (`nvme_test`) and on QEMU's emulated controller
  (`storage_demo_uefi`).
- Known hazards (README): a lost completion is not timed out; polled only; the
  controller's own time limit is not used; no real controller yet.
- Storage review fixes (2026-12-11, `plan/reviews/2026-12-11-p12-storage.md`):
  `nvme::registers` requires `mapped()`, and init refuses a doorbell stride that puts
  the I/O doorbells past it (`init_error::doorbells_unmapped`, P12S-23: the writes were
  dropped and every command hung); init refuses an MDTS below one block
  (`init_error::transfer_too_small`, P12S-24). `nvme_fuzz` checks both.
