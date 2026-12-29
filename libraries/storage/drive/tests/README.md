# What was tried by hand

## Thousands of bad days

`drive_bad_days_test` runs few seeds. On 2026-12-28 scratch copies of it ran many (Clang
20, optimized), with nothing changed but the numbers, and with two days in three on which
requests fail.

| | FAT | exFAT |
|---|---|---|
| seeds | 4,000 | 4,000 |
| days on which the station wrote to its card | 15,361 | 15,797 |
| calls broken off | 10,633 | 15,100 |
| of these, the same drive went on | 4,313 | 5,457 |
| and then the power went | 1,418 | 1,285 |
| second cuts, while the card was being mended | 3,004 | 1,978 |
| cards given up, always with a sector that nobody can read | 400 | 116 |
| files other than what the calls had said, in silence | 0 | 0 |

Before the drive kept the list of what a failed flush had left in question, the same runs
broke a rule at seed 884 on FAT (a file of 34 bytes was empty) and at seed 2,649 on exFAT.
A card without its first block was repaired from its copy in these runs. Now it is given
up, and its files are read by the copy.

A disk whose flush lies, 1,500 seeds each, three files in each: what they were after a cut.

| | FAT | exFAT |
|---|---|---|
| as told | 2,515 | 1,739 |
| as an earlier call had left them | 676 | 658 |
| gone | 498 | 751 |
| other bytes | 811 | 911 |
| cards that no repair could mend | 0 | 147 |
| a file that no call was about, wrong in silence | 0 | 0 |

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
