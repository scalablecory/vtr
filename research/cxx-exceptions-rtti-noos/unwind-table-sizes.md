# Image sizes with the unwind tables kept

Phase 13j's E2 (decision 0096 items 1 and 22): every no-OS image built with
`-funwind-tables` and linked with its tables kept (`.eh_frame_hdr` and `.eh_frame` on
x86-64, AArch64 and RV32, `.ARM.exidx` and `.ARM.extab` on Cortex-M), still with
`-fno-exceptions -fno-rtti`. Before: the tree at `8092b9c9` with the tables discarded.
After: the same tree with E2's toolchain and linker-script changes, RV32 linked by
`ld.lld-20` (the bare-metal GNU ld has no `--eh-frame-hdr`), Cortex-M with
`--no-merge-exidx-entries` and the three EHABI personality stubs (40 bytes of code).

- **Observed:** 2026-12-13, the five no-OS presets built in one worktree, ccache warm;
  sizes do not depend on load.
- **Reproduced:** `sizes.py ROOT OUT.json` (allocated section bytes per `.elf` under the
  five presets' build trees) before and after, then `compare.py BEFORE.json
  AFTER.json`. Code is `.text` (and `.vectors`); unwind tables are `.eh_frame`,
  `.eh_frame_hdr`, `.ARM.exidx`, `.ARM.extab` and `.gcc_except_table`; allocated is
  every allocated section with contents (no `.bss`).

The tables add 6 to 11% on x86-64, 5 to 8% on AArch64, 2 to 9% on Cortex-M and 17 to 21%
on RV32, inside the research's estimate (3 to 13% of code, 14 to 22% on RV32). Code is
unchanged on the DWARF targets; RV32's moves by up to 0.5% because lld relaxes
differently from GNU ld. The gpsdo-hat image's flash budget (`link.ld`, 256 KiB) holds:
82,548 bytes. No footprint gate held a size that needed a new baseline; the gates are
symbol checks.

| Preset | Images | Code before | Code after | Unwind tables | Allocated before | Allocated after | Growth |
|---|---:|---:|---:|---:|---:|---:|---:|
| kvm-x86_64 | 30 | 3840065 | 3840065 | 424512 | 4458154 | 4882666 | 9.5% |
| qemu-aarch64-kernel | 32 | 4149556 | 4149556 | 323372 | 4706716 | 5030088 | 6.9% |
| qemu-aarch64 | 24 | 2641908 | 2641908 | 211716 | 2969108 | 3180824 | 7.1% |
| qemu-cortex-m | 6 | 145212 | 145420 | 5748 | 171947 | 178163 | 3.6% |
| qemu-riscv32 | 10 | 131750 | 131186 | 27596 | 162022 | 188902 | 16.6% |

| Image | Code before | Code after | Unwind tables | Allocated before | Allocated after | Growth |
|---|---:|---:|---:|---:|---:|---:|
| kvm-x86_64/boot_smoke | 67 | 67 | 72 | 303 | 375 | 23.8% |
| kvm-x86_64/entropy_test | 22499 | 22499 | 2440 | 29872 | 32312 | 8.2% |
| kvm-x86_64/exec_data_demo | 19125 | 19125 | 1976 | 26058 | 28034 | 7.6% |
| kvm-x86_64/fault_demo | 19125 | 19125 | 1976 | 26042 | 28018 | 7.6% |
| kvm-x86_64/freestanding_link_probe | 85450 | 85450 | 6204 | 94623 | 100827 | 6.6% |
| kvm-x86_64/memory_demo | 19754 | 19754 | 2088 | 26815 | 28903 | 7.8% |
| kvm-x86_64/mmio_demo | 21338 | 21338 | 2144 | 28575 | 30719 | 7.5% |
| kvm-x86_64/mq_echo_uefi | 63735 | 63735 | 7660 | 78696 | 86356 | 9.7% |
| kvm-x86_64/mq_http_uefi | 196102 | 196102 | 24496 | 221403 | 245899 | 11.1% |
| kvm-x86_64/null_deref_demo | 19125 | 19125 | 1976 | 26058 | 28034 | 7.6% |
| kvm-x86_64/pci_config_demo | 25226 | 25226 | 2608 | 32783 | 35391 | 8.0% |
| kvm-x86_64/pci_config_nomcfg_demo | 22618 | 22618 | 2368 | 30111 | 32479 | 7.9% |
| kvm-x86_64/runtime_bench | 27626 | 27626 | 2188 | 35047 | 37235 | 6.2% |
| kvm-x86_64/smp_console_demo | 25255 | 25255 | 2992 | 33024 | 36016 | 9.1% |
| kvm-x86_64/smp_demo | 33783 | 33783 | 4684 | 45936 | 50620 | 10.2% |
| kvm-x86_64/smp_doorbell_demo | 31927 | 31927 | 4360 | 43064 | 47424 | 10.1% |
| kvm-x86_64/smp_overflow_demo | 33879 | 33879 | 4724 | 46056 | 50780 | 10.3% |
| kvm-x86_64/smp_short_demo | 26007 | 26007 | 3128 | 33988 | 37116 | 9.2% |
| kvm-x86_64/stack_overflow_demo | 19157 | 19157 | 2008 | 26106 | 28114 | 7.7% |
| kvm-x86_64/storage_demo_uefi | 351066 | 351066 | 41912 | 386363 | 428275 | 10.8% |
| kvm-x86_64/tick_demo | 30538 | 30538 | 4172 | 41307 | 45479 | 10.1% |
| kvm-x86_64/web_app_uefi | 270678 | 270678 | 30812 | 298347 | 329159 | 10.3% |
| kvm-x86_64/web_app_uefi_e1000e | 262294 | 262294 | 30180 | 321227 | 351407 | 9.4% |
| kvm-x86_64/web_app_uefi_e1000e_test | 282502 | 282502 | 31700 | 341675 | 373375 | 9.3% |
| kvm-x86_64/web_app_uefi_igb | 262822 | 262822 | 30268 | 321739 | 352007 | 9.4% |
| kvm-x86_64/web_app_uefi_igb_test | 283030 | 283030 | 31780 | 342187 | 373967 | 9.3% |
| kvm-x86_64/web_app_uefi_test | 291206 | 291206 | 32348 | 319131 | 351479 | 10.1% |
| kvm-x86_64/web_app_uefi_tls | 532463 | 532463 | 54324 | 582820 | 637144 | 9.3% |
| kvm-x86_64/web_app_uefi_tls_test | 542543 | 542543 | 54948 | 592756 | 647704 | 9.3% |
| kvm-x86_64/write_text_demo | 19125 | 19125 | 1976 | 26042 | 28018 | 7.6% |
| qemu-aarch64-kernel/freestanding_link_probe | 94652 | 94652 | 6084 | 101729 | 107813 | 6.0% |
| qemu-aarch64-kernel/kernel_bcm_demo | 57788 | 57788 | 5132 | 67301 | 72433 | 7.6% |
| qemu-aarch64-kernel/kernel_bus_demo | 70196 | 70196 | 5292 | 81813 | 87105 | 6.5% |
| qemu-aarch64-kernel/kernel_coherence_demo | 47988 | 47988 | 4208 | 54705 | 58913 | 7.7% |
| qemu-aarch64-kernel/kernel_doorbell_demo | 54132 | 54132 | 5160 | 63445 | 68605 | 8.1% |
| qemu-aarch64-kernel/kernel_gem_demo | 84412 | 84412 | 6948 | 127837 | 134785 | 5.4% |
| qemu-aarch64-kernel/kernel_mini_uart_demo | 57788 | 57788 | 5164 | 67341 | 72505 | 7.7% |
| qemu-aarch64-kernel/kernel_pci_aer_demo | 71004 | 71004 | 5024 | 79081 | 84105 | 6.4% |
| qemu-aarch64-kernel/kernel_pci_demo | 68956 | 68956 | 4944 | 76873 | 81817 | 6.4% |
| qemu-aarch64-kernel/kernel_poweroff_demo | 39356 | 39356 | 3236 | 44937 | 48173 | 7.2% |
| qemu-aarch64-kernel/kernel_reset_demo | 39356 | 39356 | 3292 | 44969 | 48261 | 7.3% |
| qemu-aarch64-kernel/kernel_runtime_bench | 41524 | 41524 | 3456 | 47213 | 50669 | 7.3% |
| qemu-aarch64-kernel/kernel_smp_demo | 56180 | 56180 | 5412 | 66789 | 72201 | 8.1% |
| qemu-aarch64-kernel/kernel_soc_demo | 53812 | 53812 | 3812 | 63149 | 66961 | 6.0% |
| qemu-aarch64-kernel/kernel_uart_bulk_demo | 61884 | 61884 | 5544 | 73269 | 78813 | 7.6% |
| qemu-aarch64-kernel/kernel_uart_demo | 61884 | 61884 | 5440 | 73109 | 78549 | 7.4% |
| qemu-aarch64-kernel/kernel_uart_input_demo | 59836 | 59836 | 5336 | 70301 | 75637 | 7.6% |
| qemu-aarch64-kernel/kernel_usb_demo | 88628 | 88628 | 7472 | 102357 | 109829 | 7.3% |
| qemu-aarch64-kernel/kernel_validate | 62004 | 62004 | 4756 | 70193 | 74949 | 6.8% |
| qemu-aarch64-kernel/kernel_xhci_demo | 123324 | 123324 | 9884 | 139069 | 148953 | 7.1% |
| qemu-aarch64-kernel/kernel_xhci_hub_demo | 133564 | 133564 | 10500 | 149565 | 160065 | 7.0% |
| qemu-aarch64-kernel/kernel_xhci_kbd_demo | 115132 | 115132 | 8980 | 129501 | 138481 | 6.9% |
| qemu-aarch64-kernel/rpi_3b_bench | 96820 | 96820 | 8104 | 110829 | 118933 | 7.3% |
| qemu-aarch64-kernel/rpi_3b_sd | 82364 | 82364 | 6944 | 95821 | 102765 | 7.2% |
| qemu-aarch64-kernel/rpi_zero_2w_bench | 88628 | 88628 | 7600 | 102397 | 109997 | 7.4% |
| qemu-aarch64-kernel/web_app_kernel | 285104 | 285104 | 21644 | 340221 | 361865 | 6.4% |
| qemu-aarch64-kernel/web_app_kernel_test | 303536 | 303536 | 22548 | 358837 | 381385 | 6.3% |
| qemu-aarch64-kernel/web_app_rpi_3b | 352808 | 352808 | 26824 | 384485 | 411309 | 7.0% |
| qemu-aarch64-kernel/web_app_rpi_3b_lan | 365096 | 365096 | 27536 | 397101 | 424637 | 6.9% |
| qemu-aarch64-kernel/web_app_rpi_3b_test | 373288 | 373288 | 27920 | 405357 | 433277 | 6.9% |
| qemu-aarch64-kernel/web_app_rpi_zero_2w | 320040 | 320040 | 24064 | 349149 | 373213 | 6.9% |
| qemu-aarch64-kernel/web_app_rpi_zero_2w_test | 338472 | 338472 | 25112 | 367973 | 393085 | 6.8% |
| qemu-aarch64/a64_boot_smoke | 26864 | 26864 | 2276 | 32533 | 34809 | 7.0% |
| qemu-aarch64/a64_dma_demo | 27180 | 27180 | 2372 | 32977 | 35349 | 7.2% |
| qemu-aarch64/a64_exec_data_demo | 26864 | 26864 | 2276 | 32549 | 34825 | 7.0% |
| qemu-aarch64/a64_handler_stack_demo | 26864 | 26864 | 2276 | 32565 | 34841 | 7.0% |
| qemu-aarch64/a64_null_deref_demo | 26864 | 26864 | 2276 | 32549 | 34825 | 7.0% |
| qemu-aarch64/a64_runtime_bench | 33204 | 33204 | 2508 | 39321 | 41829 | 6.4% |
| qemu-aarch64/a64_simd_demo | 27060 | 27060 | 2356 | 33233 | 35589 | 7.1% |
| qemu-aarch64/a64_smp_console_demo | 31476 | 31476 | 3084 | 38241 | 41325 | 8.1% |
| qemu-aarch64/a64_smp_demo | 41716 | 41716 | 4276 | 52437 | 56713 | 8.2% |
| qemu-aarch64/a64_smp_doorbell_demo | 39668 | 39668 | 4024 | 49093 | 53117 | 8.2% |
| qemu-aarch64/a64_smp_overflow_demo | 41716 | 41716 | 4316 | 52461 | 56777 | 8.2% |
| qemu-aarch64/a64_smp_short_demo | 33524 | 33524 | 3192 | 40497 | 43689 | 7.9% |
| qemu-aarch64/a64_stack_overflow_demo | 26864 | 26864 | 2316 | 32549 | 34865 | 7.1% |
| qemu-aarch64/a64_tick_demo | 39348 | 39348 | 3816 | 48861 | 52677 | 7.8% |
| qemu-aarch64/a64_undefined_demo | 26864 | 26864 | 2276 | 32565 | 34841 | 7.0% |
| qemu-aarch64/a64_write_text_demo | 26864 | 26864 | 2276 | 32533 | 34809 | 7.0% |
| qemu-aarch64/freestanding_link_probe | 76212 | 76212 | 5064 | 83409 | 88473 | 6.1% |
| qemu-aarch64/mq_echo_uefi | 66292 | 66292 | 6108 | 79293 | 85401 | 7.7% |
| qemu-aarch64/mq_http_uefi | 185564 | 185564 | 16824 | 208401 | 225225 | 8.1% |
| qemu-aarch64/storage_demo_uefi | 330164 | 330164 | 23956 | 358989 | 382945 | 6.7% |
| qemu-aarch64/web_app_uefi | 251084 | 251084 | 20728 | 276025 | 296753 | 7.5% |
| qemu-aarch64/web_app_uefi_test | 267468 | 267468 | 21544 | 292617 | 314161 | 7.4% |
| qemu-aarch64/web_app_uefi_tls | 476996 | 476996 | 35612 | 523681 | 559293 | 6.8% |
| qemu-aarch64/web_app_uefi_tls_test | 485188 | 485188 | 35964 | 531729 | 567693 | 6.8% |
| qemu-cortex-m/cm_constrained_demo | 11296 | 11336 | 928 | 14792 | 15811 | 6.9% |
| qemu-cortex-m/cm_frames_demo | 12024 | 12064 | 972 | 15604 | 16667 | 6.8% |
| qemu-cortex-m/cm_overflow_demo | 3376 | 3416 | 320 | 4402 | 4813 | 9.3% |
| qemu-cortex-m/cm_runtime_bench | 8464 | 8504 | 668 | 11177 | 11936 | 6.8% |
| qemu-cortex-m/freestanding_link_probe | 43140 | 43180 | 988 | 45304 | 46388 | 2.4% |
| qemu-cortex-m/gpsdo_hat_fw | 66912 | 66920 | 1872 | 80668 | 82548 | 2.3% |
| qemu-riscv32/freestanding_link_probe | 47898 | 47670 | 5700 | 51162 | 56650 | 10.7% |
| qemu-riscv32/rv_constrained_demo | 13324 | 13254 | 3724 | 17336 | 21006 | 21.2% |
| qemu-riscv32/rv_frames_demo | 14156 | 14070 | 3908 | 18404 | 22242 | 20.9% |
| qemu-riscv32/rv_guard_load_demo | 4386 | 4396 | 948 | 5834 | 6808 | 16.7% |
| qemu-riscv32/rv_guard_top_demo | 4386 | 4396 | 948 | 5834 | 6808 | 16.7% |
| qemu-riscv32/rv_overflow_demo | 4402 | 4412 | 992 | 5810 | 6828 | 17.5% |
| qemu-riscv32/rv_plic_demo | 11012 | 10960 | 2892 | 14780 | 17532 | 18.6% |
| qemu-riscv32/rv_plic_no_sink_demo | 11028 | 10976 | 2892 | 14800 | 17552 | 18.6% |
| qemu-riscv32/rv_plic_overlap_demo | 11028 | 10976 | 2892 | 14824 | 17576 | 18.6% |
| qemu-riscv32/rv_runtime_bench | 10130 | 10076 | 2700 | 13238 | 15900 | 20.1% |
