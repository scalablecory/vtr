# AArch64 kernel-image profile (decision 0048): the compiler and flags of the UEFI
# profile (aarch64-freestanding.cmake), composed by platforms/aarch64-kernel into images
# a board's firmware enters as it enters a Linux kernel (the Pi's kernel8.img; QEMU's
# -kernel on raspi3b, raspi4b, virt and xlnx-zcu102).
include(${CMAKE_CURRENT_LIST_DIR}/aarch64-freestanding.cmake)
# -mstrict-align: the image runs its entry, relocation and the device-tree parse with the
# MMU off, where all memory is Device memory and any unaligned access faults (QEMU 11
# enforces it: a 16-byte `stur q0` at an 8-byte-aligned stack slot). UEFI enters with the
# MMU on, so the UEFI profile does not pay for this.
string(APPEND CMAKE_CXX_FLAGS_INIT " -mstrict-align")
string(APPEND CMAKE_C_FLAGS_INIT " -mstrict-align")
# The registry's freestanding profile (cmake/registry.json), in place of the processor.
set(VTR_FREESTANDING_PROFILE aarch64-kernel CACHE STRING "" FORCE)
