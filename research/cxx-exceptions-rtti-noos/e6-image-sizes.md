# Image sizes before and after exceptions and RTTI are on (13j's E6)

What turning on `-fexceptions -frtti` tree-wide and linking `libraries/core/unwind` and
`libraries/core/cxxabi` into every image cost the no-OS images and the hosted web-app
programs. Nothing throws in the tree yet (decision 0096 item 22: E8 lands the kinds), so
this is the cost of being able to: landing pads and their call-site tables, the
unwinder and runtime, the per-core exception state.

- **Observed:** 2026-12-14. "Before" is the tree at the 13j E6 branch's base plus the
  documentation-only marker commit (`-fno-exceptions -fno-rtti` in `vtr_profile`);
  "after" is the E6 branch's flag flip, with the per-core state in `.bss`. Every image
  built by `tools/ci.sh build-test` on its preset, each preset configured fresh. Sizes
  do not depend on load.
- **Reproduced:** `llvm-size-20 -A` of each `.elf`, grouped: text (`.text*`), rodata
  (`.rodata*`), data (`.data*`, `.sdata*`, `.got*`, `.init_array`), unwind tables
  (`.eh_frame`, `.eh_frame_hdr`, `.ARM.exidx`, `.ARM.extab`), LSDAs
  (`.gcc_except_table`), bss (`.bss*`, `.sbss*`, page tables and stacks). "Image" is
  everything but bss and debug sections.

## No-OS images

| Image | text | rodata | data | unwind tables | LSDAs | bss | image before | after | delta |
|---|---|---|---|---|---|---|---|---|---|
| kvm-x86_64/web_app_uefi | 270678 → 293334 | 18656 → 19424 | 3720 → 3784 | 30812 → 33280 | 0 → 1628 | 8445987 → 8458275 | 323866 | 351450 | +27584 (+8.5%) |
| kvm-x86_64/web_app_uefi_e1000e | 262294 → 284934 | 18912 → 19680 | 34680 → 34728 | 30180 → 32648 | 0 → 1628 | 8417315 → 8429603 | 346066 | 373618 | +27552 (+8.0%) |
| kvm-x86_64/web_app_uefi_igb | 262822 → 285462 | 18896 → 19664 | 34680 → 34728 | 30268 → 32736 | 0 → 1628 | 8417315 → 8429603 | 346666 | 374218 | +27552 (+7.9%) |
| kvm-x86_64/web_app_uefi_test | 291206 → 314486 | 18832 → 19744 | 3752 → 3800 | 32348 → 34832 | 0 → 1772 | 8970275 → 8982563 | 346138 | 374634 | +28496 (+8.2%) |
| kvm-x86_64/web_app_uefi_tls | 532463 → 557807 | 40240 → 42320 | 4104 → 4680 | 54324 → 58360 | 0 → 3188 | 11825187 → 11837475 | 631131 | 666355 | +35224 (+5.6%) |
| kvm-x86_64/freestanding_link_probe | 85450 → 112087 | 5440 → 7536 | 1920 → 2512 | 6204 → 9684 | 0 → 600 | 466978 → 479266 | 99014 | 132419 | +33405 (+33.7%) |
| qemu-aarch64/web_app_uefi | 251084 → 271760 | 17224 → 17456 | 3240 → 3296 | 20728 → 22924 | 0 → 1936 | 8532120 → 8540312 | 292276 | 317372 | +25096 (+8.6%) |
| qemu-aarch64/web_app_uefi_tls | 476996 → 495624 | 37840 → 38072 | 3624 → 3680 | 35612 → 38368 | 0 → 3664 | 11911320 → 11915416 | 554072 | 579408 | +25336 (+4.6%) |
| qemu-aarch64/freestanding_link_probe | 76212 → 103020 | 4648 → 6200 | 1480 → 2096 | 5064 → 7888 | 0 → 840 | 553112 → 557208 | 87404 | 120044 | +32640 (+37.3%) |
| qemu-aarch64-kernel/web_app_kernel | 285104 → 287164 | 16384 → 16488 | 34352 → 34408 | 21644 → 22772 | 0 → 1824 | 8519840 → 8523936 | 357484 | 362656 | +5172 (+1.4%) |
| qemu-aarch64-kernel/web_app_rpi_3b | 352808 → 373484 | 22456 → 22520 | 3832 → 3864 | 26824 → 29472 | 0 → 4344 | 7622816 → 7626912 | 405920 | 433684 | +27764 (+6.8%) |
| qemu-aarch64-kernel/web_app_rpi_3b_lan | 365096 → 385772 | 22640 → 22864 | 3880 → 3936 | 27536 → 30512 | 0 → 5232 | 7618720 → 7622816 | 419152 | 448316 | +29164 (+7.0%) |
| qemu-aarch64-kernel/web_app_rpi_zero_2w | 320040 → 338668 | 20464 → 20528 | 3640 → 3672 | 24064 → 26464 | 0 → 2872 | 7622816 → 7626912 | 368208 | 392204 | +23996 (+6.5%) |
| qemu-aarch64-kernel/freestanding_link_probe | 94652 → 121460 | 4336 → 5888 | 1648 → 2264 | 6084 → 8912 | 0 → 808 | 569504 → 573600 | 106720 | 139332 | +32612 (+30.6%) |
| qemu-riscv32/freestanding_link_probe | 47670 → 59048 | 3200 → 5344 | 80 → 252 | 5700 → 9628 | 0 → 72 | 67808 → 84192 | 56650 | 74344 | +17694 (+31.2%) |
| qemu-cortex-m/gpsdo_hat_fw | 66648 → 70988 | 13512 → 13536 | 224 | 1872 → 2164 | 0 | 53760 → 54656 | 82548 | 87204 | +4656 (+5.6%) |
| qemu-cortex-m/freestanding_link_probe | 43932 → 50248 | 2056 → 3792 | 108 → 272 | 1028 → 1804 | 0 | 67768 → 84152 | 47572 | 56564 | +8992 (+18.9%) |

The `_test` variants of each web-app image grow by the same amounts, within 1 KB. The
Cortex-M LSDAs sit in `.ARM.extab`, counted with the unwind tables.

## Hosted web-app programs (linux-gcc, the toolchain's runtime)

| Program | text | rodata | `.eh_frame` | LSDAs |
|---|---|---|---|---|
| web_app_linux | 141273 → 153977 (+9.0%) | 17060 → 17156 | 24992 → 25280 | 0 → 2388 |
| web_app_linux_tls | 320577 → 340865 (+6.3%) | 35312 → 35504 | 56940 → 57516 | 0 → 3888 |
| web_app_tap | 227926 → 241558 (+6.0%) | 19584 → 19680 | 37660 → 38060 | 0 → 2652 |
| web_app_tap_tls | 406465 → 427841 (+5.3%) | 37904 → 38096 | 69668 → 70324 | 0 → 4156 |

## Where the growth is

- **The unwinder, once anything can unwind.** A cleanup landing pad ends in
  `_Unwind_Resume`, which brings the two-phase unwinder: in kvm-x86_64 `web_app_uefi`
  21.7 KB of the 22.7 KB of new text is `vtr::unwind` (one pad, in `vtr::exec::run`, is
  enough), and 2.1 KB is `cxxabi`. `web_app_kernel` keeps only 3.3 KB of the unwinder: no
  pad there resumes, so `--gc-sections` drops the rest. Counted with
  `llvm-nm-20 -C -S` over the unwinder's and runtime's symbols.
- **Landing pads and LSDAs** in the compositions' own code: 1.6 to 5.2 KB of
  `.gcc_except_table` and the pads' code in `.text`; the hosted programs show this alone
  (5 to 9% of text), as their runtime is the shared libstdc++.
- **The per-core state**, in `.bss`: 768 bytes a core on the 64-bit targets (12 KB for
  kvm-x86_64's 16 cores, 6 KB for qemu-aarch64's 8), 656 on RV32, 884 on Cortex-M with
  its stack of running cleanups. Held to 896 bytes a core by
  `freestanding_link_probe_cxxabi_state`. While each state's core index was set at
  compile time the array was in `.data`, 12 KB of the x86-64 image file; it is now set
  by the core on first use.
- **The link probe** links every library whole, so it carries the whole runtime: 26 to
  27 KB of text on the 64-bit targets, 11 KB on RV32, 6 KB on Cortex-M. Its bss growth on
  RV32 and Cortex-M (16 KB) is alignment: the state moved its 64 KB page region to the
  next aligned boundary.
- **Cortex-M `gpsdo_hat_fw`**: 4.3 KB of text and 0.3 KB of index for 87 KB of image,
  and 896 bytes of RAM; inside its `link.ld` budgets.
