# storage-demo

Decision 0051's storage stack on QEMU: a bootable UEFI image (`storage_demo_uefi`, built
for the tree's architecture, x86-64 or AArch64) that drives every virtio-blk device it
finds with `virtio::blk_device`, and the first NVMe controller with `nvme::device`,
polled on one core.

**What it overwrites.** Steps 3 and 4 write to the test disk, and step 5 to the whole NVMe
namespace, only when the owner has put the mark there
(`vtr/block/testing/overwrite_mark.hpp`): at the start of partition 2, which stands for
both partitions, and at the start of the namespace. A disk without it is read only, the
log says why and what to write there, and the demo still ends well. The contract
overwrites the mark, so each run needs it again.

1. The boot ESP (QEMU's first virtio-blk disk, a FAT superfloppy): mounted read-only with
   `fat::volume`, the image's own boot file (`EFI/BOOT/BOOTX64.EFI` or `BOOTAA64.EFI`)
   found and read whole; it must start with "MZ".
2. The test disk (64 MiB, made by the test): its GPT read with `partition::read_table`,
   both headers valid.
3. The block contract (`vtr/io/testing/block_contract.hpp`) on partition 2 through
   `block::slice`: the same cases the simulated device, the Linux file backend and the
   driver's device model pass, now against QEMU's virtio-blk.
4. Partition 1 (FAT16 by `mkfs.fat`): mounted, `HELLO.TXT` (written by mtools) read, a
   directory and a 40,000-byte file with long names written, the volume checked with
   `fat::check` and unmounted.
5. The NVMe disk (32 MiB, blank but for the mark; QEMU's emulated controller, found by its
   PCI class and driven with `nvme::device` through `nvme::pci_registers`): the block
   contract on its namespace, then `fat::format` on the whole namespace (FAT16),
   `NVME.TXT` (12,345 bytes) written, a file of 64 KiB written and read back with the time
   of each beside that of one request of its size, the volume checked and unmounted, and
   the controller shut down (CC.SHN).

The drivers throw their failures (decision 0096). FAT and the partition reader take them
in the old form until 13j's E9: the image builds each disk as its legacy alias
(`virtio::legacy::blk_device`, `nvme::legacy::device`), and the block contract runs on the
converted driver underneath (`converted()`), with the suite's converted checks (a refused
request throws `invalid_argument` with the lease back in the pool).

## Test

`storage_demo_uefi` (ctest, labels `qemu;storage`, in `kvm-x86_64` and `qemu-aarch64`):
`tests/storage_test.py` makes the disk (sgdisk, mkfs.fat, mcopy), boots the image with it
as a second virtio-blk device (`qemu_run.Guest(drives=...)`) and the NVMe disk as the
namespace of a `-device nvme` (`nvme_drives=...`), requires every stage's line and exit
status 0, then checks the disks on the host: `sgdisk -v` finds no problem, `fsck.fat -n`
passes on partition 1 and on the NVMe disk, and `mtype` reads back both of the guest's
files byte for byte. Without the host tools it is skipped (exit 77). It passed on both
presets on 2026-12-11 (x86-64 under KVM, AArch64 under TCG), and again with the NVMe stage
the same day (QEMU 8.2's `nvme`: 65,536 blocks of 512 bytes, MDTS allowing the 128 KiB
default, a volatile cache; no bad completions).

`storage_demo_unmarked_uefi` boots the same image with both disks unmarked, the namespace
with bytes at 1 KiB as a file system leaves them: the log names the missing mark for each,
no stage writes, the exit status is 0, and both disks are byte for byte what they were.

## Limits

Polled (no MSI-X vector), one core, one request queue per disk; at most two virtio-blk
disks and one NVMe controller (its first active namespace).
