// The display on the UEFI platforms (decision 0108, item 28), shared by x86_64-uefi and
// aarch64-uefi: an entry point that finds the firmware's framebuffer (hal/uefi gop.hpp)
// before the platform's efi_main exits boot services, and `platform::display()`, which
// maps it write-combining (Normal Non-cacheable on AArch64) and describes it for
// text_grid.
//
// Linked only into an image that links vtr::platform-display: that target makes
// vtr_display_efi_main the image's entry (the linker's -e), so an image without it has
// the same entry, code and data as before. An image that calls display() without it
// gets display_absent::not_linked.
#include <cstddef>
#include <cstdint>
#include <expected>
#include <vtr/platform/platform.hpp>
#include <vtr/uefi/gop.hpp>

namespace vtr::platform {
namespace {
// What the entry found; set once, before boot services end, and read after.
constinit std::expected<uefi::framebuffer, uefi::display_absent> found =
    std::unexpected(uefi::display_absent::not_linked);
// The view display() returned, once mapped.
constinit std::expected<text_grid::framebuffer_view, uefi::display_absent> mapped =
    std::unexpected(uefi::display_absent::not_linked);
constinit bool mapping_done = false;
} // namespace

std::expected<text_grid::framebuffer_view, uefi::display_absent> display() noexcept {
  if (mapping_done || !found)
    return mapping_done ? mapped : std::unexpected(found.error());
  mapping_done = true;
  volatile void* at = map_write_combining(phys_addr{found->base}, found->size);
  if (at == nullptr)
    mapped = std::unexpected(uefi::display_absent::unmappable);
  else
    mapped = uefi::view_of(*found, static_cast<std::byte*>(const_cast<void*>(at)));
  return mapped;
}

} // namespace vtr::platform

extern "C" VTR_EFIAPI std::uint64_t efi_main(void* image, vtr::uefi::system_table* st);

// The image's entry when it links vtr::platform-display: the firmware's framebuffer is
// recorded (and kept out of conventional memory) while boot services still run, then the
// platform boots as always.
extern "C" VTR_EFIAPI std::uint64_t vtr_display_efi_main(void* image, vtr::uefi::system_table* st) {
  vtr::platform::found = vtr::uefi::locate_framebuffer(*st->boot);
  if (vtr::platform::found)
    vtr::uefi::reserve_framebuffer(*st->boot, *vtr::platform::found);
  return efi_main(image, st);
}
