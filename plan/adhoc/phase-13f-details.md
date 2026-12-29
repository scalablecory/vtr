# Phase 13f: the detail of its long items

Moved word for word from [the plan](../phase-13f-peripheral-drivers.md).

## 12. FAT and exFAT in runs of sectors

12. FAT and exFAT in runs of sectors. Not on hello-web's path; last for that reason.
- **Defect**, until 2026-12-23: a file read asked the device for one sector at a time and
  copied it: 64 KiB were 128 requests.
- **A USB stick on QEMU** (2026-12-23, three runs, a load of 1 on 32 threads): the
  64 KiB take 0.41 to 0.46 ms by one request and 12.8 to 13.6 ms by 128 over xHCI, 0.47
  to 0.48 and 24.4 to 25.0 ms over DWC2. With 4 KiB blocks, 16 requests take 2.1 to
  2.3 ms. These are the device's requests alone, with no file system
  (`kernel_xhci_storage_virt_qemu`, `kernel_usb_storage_raspi3b_qemu`; a real stick
  prints the same line).
- **Ends with no change if** 64 KiB from QEMU's SD card and NVMe take under twice as
  long as one request of that size. Not met on NVMe (kvm-x86_64, through the old FAT):
  8.1 to 8.4 ms read, 8.3 to 9.0 ms written, against 0.10 to 0.11 ms for one request.
  Met on SD, for a reason of QEMU's own (below), so the change went ahead.
- **Change:** whole sectors in neighbouring clusters go straight to or from the caller's
  buffer; the cache keeps the ends and the tables. FAT first, then exFAT.
  **Given up:** one path for all data.
- **Size:** estimated 600 bytes, measured 2.0 KB (x86-64) and 1.0 KB (aarch64) of
  `.text` for a FAT volume type, accepted by the PC's lead (2026-12-23); now 1.5 and 0.7
  KB, since two helpers are compiled once. exFAT takes 2.0 and 1.3 KB; the PC's lead had
  asked to be told above 2.5. The estimate, in this plan, was wrong. Who pays, `.text` in
  bytes of one object file; the cache's fix (below) came first and made FAT smaller:

  | A program that | kvm-x86_64: before, fix, runs | qemu-aarch64: before, fix, runs |
  |---|---|---|
  | uses no FAT | 10,643, 10,643, 10,643 | 11,468, 11,468, 11,468 |
  | reads files | 70,018, 69,473, 70,975 | 65,976, 65,824, 66,540 |
  | reads and writes | 71,377, 70,832, 72,334 | 67,188, 67,036, 67,740 |

  | A program that | kvm-x86_64: fix, runs | qemu-aarch64: fix, runs |
  |---|---|---|
  | uses no exFAT | 10,643, 10,643 | 11,468, 11,468 |
  | reads files | 75,006, 76,321 | 69,952, 70,568 |
  | reads and writes | 78,501, 80,550 | 73,072, 74,388 |

  So a FAT volume is 57 to 62 KB in all. `storage_demo_uefi`, with three FAT
  volume types, grows by 6,144 and 4,096 bytes for both changes together.
- **Regression guard:** the crash sweeps at every write, the fuzz targets, `fsck`, a
  count of requests, and a case with a dirty cached sector inside a run.
