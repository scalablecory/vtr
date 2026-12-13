# cmake

Shared CMake modules. The build profiles themselves (compilers, sanitizers, optimization)
are the presets in `CMakePresets.json` at the root.

- `vtr.cmake`: the warnings (`vtr_warnings`) and the compile profile (`vtr_profile`: no
  exceptions or RTTI, section garbage collection, `-ffp-contract=off`), the component
  helpers (`vtr_library`, `vtr_test`, `vtr_benchmark`, `vtr_example`, `vtr_fuzz`), the
  package-config export of each library, and the manifest `tools/check-deps` reads.
- `vtr-native.cmake`: bootable images for the freestanding profiles (`vtr_uefi_image`,
  `vtr_kernel_image`, `vtr_mcu_image`, `vtr_dtb`) and their QEMU tests (`vtr_qemu_test`).
- `registry.json`: every component with its area or backend, and which freestanding
  profiles build it; the root `CMakeLists.txt` and the tools read it.
- `toolchains/`: toolchain files for the cross and freestanding builds (x86-64, AArch64
  UEFI and kernel images, Cortex-M33, RV32, hosted AArch64).
