// The running image's own unwind tables, through the symbols its linker script defines
// around them: `__eh_frame_hdr_start`/`_end` and `__eh_frame_start`/`_end` for DWARF
// (tools/image-builder/uefi.ld, platforms/aarch64-kernel/kernel.ld,
// platforms/riscv32-virt/link.ld), `__exidx_start`/`_end` and `__extab_start`/`_end`
// for the Arm EHABI (platforms/mps2-an505/link.ld, platforms/rp2350-gpsdo-hat/link.ld).
// Defined by src/image_tables.cpp in the no-OS builds of x86-64, AArch64, RV32 and
// 32-bit Arm; an image linked with another script must define the same four symbols.
#pragma once

#include <vtr/unwind/arch.hpp>
#include <vtr/unwind/ehabi.hpp>
#include <vtr/unwind/table.hpp>

namespace vtr::unwind {

#if defined(VTR_UNWIND_DWARF)
// The image's tables; their addresses are where they are loaded (a relocated image's
// too: the symbols are resolved pc-relative).
tables<native_arch::word> image_tables() noexcept;
#elif defined(VTR_UNWIND_EHABI)
// The image's index and table entries, at their addresses.
ehabi::tables image_tables() noexcept;
#endif

} // namespace vtr::unwind
