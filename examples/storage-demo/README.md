# storage-demo

Decision 0051's storage stack on QEMU: a bootable UEFI image (`storage_demo_uefi`, built
for the tree's architecture, x86-64 or AArch64) that drives every virtio-blk device it
finds with `virtio::blk_device`, polled on one core.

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

## Test

`storage_demo_uefi` (ctest, labels `qemu;storage`, in `kvm-x86_64` and `qemu-aarch64`):
`tests/storage_test.py` makes the disk (sgdisk, mkfs.fat, mcopy), boots the image with it
as a second virtio-blk device (`qemu_run.Guest(drives=...)`), requires every stage's line
and exit status 0, then checks the disk on the host: `sgdisk -v` finds no problem,
`fsck.fat -n` passes on partition 1, and `mtype` reads back the guest's file byte for
byte. Without the host tools it is skipped (exit 77). It passed on both presets on
2026-12-11 (x86-64 under KVM, AArch64 under TCG).

## Limits

Polled (no MSI-X vector), one core, one request queue per disk; at most two disks.
