# 0006: Standard headers for native targets

- Status: accepted
- Date: 2026-12-06
- Phase: 0
- Governs: `cmake/toolchains/aarch64-freestanding.cmake`,
  `cmake/toolchains/x86_64-freestanding.cmake`, `tools/image-builder/elf2efi.py`,
  `tools/image-builder/uefi.ld`

## Context
UEFI applications are PE32+ images using the Microsoft x64 calling convention. The natural
triple, `x86_64-unknown-windows`, has no C++ headers. Using the host libstdc++ headers with
that triple fails: `os_defines.h` needs glibc's `<features.h>`, and even with a shim the
headers assume LP64 and GCC predefined macros (`__GCC_ATOMIC_*`, `__int128` traits) that
the Windows triple does not provide (probe run 2026-12-06).

## Alternatives
1. Freestanding libstdc++ or libc++ build for the Windows triple: a large build to maintain.
2. A project-supplied minimal header set (`<coroutine>`, `<expected>`, `<span>`, ...):
   reimplements the standard library, permanently.
3. Compile native code for `x86_64-linux-gnu` with `-ffreestanding -nostdlib`, using the
   host libstdc++ 14 headers (which support the freestanding subset, LP64, System V ABI),
   link with `ld.lld` as a static position-independent ELF, and convert the ELF to a PE32+
   EFI application with a small project tool.

## Decision
Option 3. Native x86-64 code is compiled with
`clang++-20 --target=x86_64-linux-gnu -ffreestanding -fno-exceptions -fno-rtti -mno-red-zone
-fPIE -fno-stack-protector -nostdlib`, linked by `ld.lld-20 -pie --no-dynamic-linker` with a
project linker script, and converted by `tools/image-builder/elf2efi.py`, which emits PE
sections at the ELF virtual addresses and turns `R_X86_64_RELATIVE` relocations into PE base
relocations. UEFI entry points and firmware calls use `__attribute__((ms_abi))`.

## Consequences
- glibc headers are included for macros and declarations only (`<features.h>`,
  `<string.h>`); no glibc code is linked. `__linux__` is defined in native code, so platform
  selection must never test `__linux__`; it is done by CMake targets.
- The platform provides `memcpy`, `memmove`, `memset`, `memcmp`.
- Revisit when AArch64 arrives (phase 8): the same approach works with
  `aarch64-linux-gnu` headers if installed, otherwise option 1 or 2.

## Evidence
Probes in the session of 2026-12-06: Windows triple fails as above; `x86_64-linux-gnu
-ffreestanding` compiles `<expected>`, `<coroutine>`, `<span>`, `<atomic>`, `<algorithm>`.
