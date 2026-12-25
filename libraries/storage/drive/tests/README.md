# What was tried by hand

## A card of QEMU's, and QEMU killed

On 2026-12-24 the aarch64 kernel ran on QEMU 11.1.4 (`virt`) with an SD card behind
`sdhci-pci` (ADMA2, `sd::high_speed_card`) and a task that is not in the tree. The task
wrote a numbered line with `append()`, then the number with `keep()`, printed the number,
and began again. After 1 to 25 lines QEMU got SIGKILL at a random moment, and was started
again on the same card. The next boot read both files.

| | FAT | exFAT |
|---|---|---|
| boots | 220 | 220 |
| boots that repaired the card | 219 | 219 |
| files that lacked a line or setting of a call that had returned | 0 | 0 |

At the end each log had more than 5700 lines. In up to 82 of the starts the last call was on
the card though nobody had heard its answer, which `append()` and `keep()` allow.
`fsck.fat -n` found nothing on the FAT card but its mark of being in use.

What it does not show: the host keeps each write that QEMU had answered, so nothing was
lost from a card's cache, and no sector was torn. `drive_files_test` does both, in memory.

It found one defect that no test had: `sd::high_speed_card` had no `find_medium()`, so a
drive said `no_medium` with the card in the slot. `sd_volume_test` holds that now.
