// The running image's own unwind tables, through the symbols its linker script defines
// around them (`__eh_frame_hdr_start`/`_end` and `__eh_frame_start`/`_end`:
// tools/image-builder/uefi.ld, platforms/aarch64-kernel/kernel.ld,
// platforms/riscv32-virt/link.ld). Defined by src/image_tables.cpp in the no-OS builds
// of x86-64, AArch64 and RV32; an image linked with another script must define the same
// four symbols.
#pragma once

#include <vtr/unwind/arch.hpp>
#include <vtr/unwind/table.hpp>

namespace vtr::unwind {

#if defined(__x86_64__) || defined(__aarch64__) || (defined(__riscv) && __riscv_xlen == 32)
// The image's tables; their addresses are where they are loaded (a relocated image's
// too: the symbols are resolved pc-relative).
tables<native_arch::word> image_tables() noexcept;
#endif

} // namespace vtr::unwind
