# AArch64 kernel-image profile (decision 0048): the same compiler and flags as the UEFI
# profile (aarch64-freestanding.cmake), composed by platforms/aarch64-kernel into images
# a board's firmware enters as it enters a Linux kernel (the Pi's kernel8.img; QEMU's
# -kernel on raspi3b, raspi4b, virt and xlnx-zcu102).
include(${CMAKE_CURRENT_LIST_DIR}/aarch64-freestanding.cmake)
# The registry's freestanding profile (cmake/registry.json), in place of the processor.
set(VTR_FREESTANDING_PROFILE aarch64-kernel CACHE STRING "" FORCE)
