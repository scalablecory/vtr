// The firmware's display: the Graphics Output Protocol's linear framebuffer (UEFI 2.10
// 12.9), found before ExitBootServices and kept after it in the mode the firmware chose
// (decision 0108, item 28). Nothing here sets a mode: the firmware's choice is the size
// of the QEMU window or the panel's native mode.
//
// `locate_framebuffer` asks the boot services for every handle with GOP and takes the
// first whose mode is a usable linear framebuffer, preferring a handle that is also a
// console output device (EFI_CONSOLE_OUT_DEVICE_GUID: the screen the firmware's text went
// to). `read_mode` turns one mode record into a `framebuffer`, refusing what cannot be
// drawn into: PixelBltOnly (no linear framebuffer), an unknown format, masks the grid
// cannot use, a buffer smaller than its lines. The mode record is the firmware's,
// untrusted: read_mode is tested and fuzzed on the host (uefi_gop_test, uefi_gop_fuzz).
//
// After ExitBootServices the protocol is gone but the framebuffer stays where it was,
// scanned out by the device: the image keeps the `framebuffer` value, maps the range (the
// platform's `display()`), and draws with `vtr::text_grid`.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <vtr/text_grid/pixel.hpp>
#include <vtr/uefi/uefi.hpp>

namespace vtr::uefi {

// EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID.
inline constexpr guid graphics_output_protocol = {
    0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}};
// EFI_CONSOLE_OUT_DEVICE_GUID: on the handles the firmware's console writes to.
inline constexpr guid console_out_device = {
    0xd3b36f2c, 0xd551, 0x11d4, {0x9a, 0x46, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d}};

// EFI_GRAPHICS_PIXEL_FORMAT.
enum class gop_pixel_format : std::uint32_t {
  rgb_reserved_8 = 0, // PixelRedGreenBlueReserved8BitPerColor
  bgr_reserved_8 = 1, // PixelBlueGreenRedReserved8BitPerColor
  bit_mask = 2,       // PixelBitMask
  blt_only = 3,       // PixelBltOnly: no linear framebuffer
};
// EFI_PIXEL_BITMASK.
struct gop_pixel_bitmask {
  std::uint32_t red, green, blue, reserved;
};
// EFI_GRAPHICS_OUTPUT_MODE_INFORMATION.
struct gop_mode_information {
  std::uint32_t version;
  std::uint32_t horizontal_resolution, vertical_resolution;
  gop_pixel_format pixel_format;
  gop_pixel_bitmask pixel_information;
  std::uint32_t pixels_per_scan_line;
};
// EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE.
struct gop_mode {
  std::uint32_t max_mode, mode;
  gop_mode_information* info;
  std::uint64_t size_of_info;
  std::uint64_t frame_buffer_base;
  std::uint64_t frame_buffer_size;
};
// EFI_GRAPHICS_OUTPUT_PROTOCOL: only the current mode is read.
struct graphics_output {
  void* query_mode;
  void* set_mode;
  void* blt;
  gop_mode* mode;
};

// A linear framebuffer as the firmware left it: physical `base`, `height` lines of `width`
// pixels `stride` pixels apart, in `format`; `size` is the bytes those lines span (to
// the last line's last pixel), what the platform maps and reserves, not the firmware's
// FrameBufferSize (which may be a whole BAR, and is only checked to hold them).
struct framebuffer {
  std::uint64_t base = 0, size = 0;
  std::uint32_t width = 0, height = 0, stride = 0;
  text_grid::pixel_format format{};
  friend constexpr bool operator==(const framebuffer&, const framebuffer&) = default;
};

// Why there is no framebuffer: an outcome, not a failure (no display is a normal image).
enum class display_absent : std::uint8_t {
  no_gop = 1,     // no handle has the Graphics Output Protocol
  no_mode,        // the protocol has no mode record (or one too short)
  blt_only,       // PixelBltOnly: drawing only through Blt, which ends with boot services
  unknown_format, // a pixel format past PixelBitMask
  bad_masks,      // bit masks the grid cannot draw with (text_grid::pixel_format::valid)
  bad_geometry,   // no pixels, a scan line shorter than the width, or no base address
  short_buffer,   // FrameBufferSize smaller than the lines it must hold
  unmappable,     // the platform cannot map the range (past its page tables)
  not_linked,     // the image does not link its platform's display entry
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(display_absent why) noexcept {
  switch (why) {
  case display_absent::no_gop:
    return "no Graphics Output Protocol";
  case display_absent::no_mode:
    return "GOP has no mode information";
  case display_absent::blt_only:
    return "GOP is PixelBltOnly (no linear framebuffer)";
  case display_absent::unknown_format:
    return "GOP's pixel format is unknown";
  case display_absent::bad_masks:
    return "GOP's pixel bit masks are not usable";
  case display_absent::bad_geometry:
    return "GOP's mode has no pixels, a short scan line or no base";
  case display_absent::short_buffer:
    return "GOP's framebuffer is smaller than its lines";
  case display_absent::unmappable:
    return "the framebuffer cannot be mapped";
  case display_absent::not_linked:
    return "the image does not link the display entry";
  }
  return "unknown error";
}

// The bytes a PixelBitMask pixel takes: up to its highest bit in any mask, the reserved
// one included (how EDK2's FrameBufferBltLib sizes it).
constexpr std::uint8_t bitmask_pixel_bytes(const gop_pixel_bitmask& masks) noexcept {
  const std::uint32_t all = masks.red | masks.green | masks.blue | masks.reserved;
  std::uint8_t bytes = 0;
  for (std::uint32_t rest = all; rest != 0; rest >>= 8)
    ++bytes;
  return bytes;
}

// The framebuffer `mode` describes; the reason there is none otherwise. The record at
// mode.info is read only when SizeOfInfo says it is whole.
constexpr std::expected<framebuffer, display_absent> read_mode(const gop_mode& mode) noexcept {
  if (mode.info == nullptr || mode.size_of_info < sizeof(gop_mode_information))
    return std::unexpected(display_absent::no_mode);
  const gop_mode_information& info = *mode.info;
  text_grid::pixel_format format{};
  switch (info.pixel_format) {
  case gop_pixel_format::rgb_reserved_8:
    format = text_grid::rgbx_8888;
    break;
  case gop_pixel_format::bgr_reserved_8:
    format = text_grid::bgrx_8888;
    break;
  case gop_pixel_format::bit_mask: {
    const gop_pixel_bitmask& m = info.pixel_information;
    format = {m.red, m.green, m.blue, bitmask_pixel_bytes(m)};
    if (!format.valid() || (m.reserved & (m.red | m.green | m.blue)) != 0)
      return std::unexpected(display_absent::bad_masks);
    break;
  }
  case gop_pixel_format::blt_only:
    return std::unexpected(display_absent::blt_only);
  default:
    return std::unexpected(display_absent::unknown_format);
  }
  framebuffer fb{mode.frame_buffer_base,     0,
                 info.horizontal_resolution, info.vertical_resolution,
                 info.pixels_per_scan_line,  format};
  if (fb.width == 0 || fb.height == 0 || fb.stride < fb.width || fb.base == 0)
    return std::unexpected(display_absent::bad_geometry);
  const std::uint64_t needed =
      ((std::uint64_t{fb.height} - 1) * fb.stride + fb.width) * format.bytes;
  if (mode.frame_buffer_size < needed || fb.base + needed < fb.base)
    return std::unexpected(display_absent::short_buffer);
  fb.size = needed; // the span drawn, not FrameBufferSize (framebuffer's comment)
  return fb;
}

// The framebuffer as a text_grid view, at the address it is mapped at (`mapped`: the
// platform's identity map gives the physical base).
constexpr text_grid::framebuffer_view view_of(const framebuffer& fb, std::byte* mapped) noexcept {
  return {mapped, fb.width, fb.height, fb.stride, fb.format};
}

// One GOP the firmware offers: its mode, and whether its handle is a console output.
struct gop_candidate {
  const gop_mode* mode = nullptr;
  bool console = false;
};

// The framebuffer to use among `candidates`: the first usable one on a console output
// handle, else the first usable one, else the reason the first candidate is not usable
// (no_mode for a protocol with a null Mode; no_gop when there is no candidate).
template <class Candidates>
constexpr std::expected<framebuffer, display_absent>
choose_framebuffer(const Candidates& candidates) noexcept {
  std::expected<framebuffer, display_absent> first = std::unexpected(display_absent::no_gop);
  bool have_first = false;
  for (const gop_candidate& c : candidates) {
    const std::expected<framebuffer, display_absent> fb =
        c.mode != nullptr ? read_mode(*c.mode) : std::unexpected(display_absent::no_mode);
    if (fb && c.console)
      return fb;
    if (!have_first || (!first && fb)) {
      first = fb;
      have_first = true;
    }
  }
  return first;
}

// The GOP handles the firmware may list before the rest are ignored.
inline constexpr std::size_t max_gop_handles = 8;

// Asks the firmware (before ExitBootServices) for the framebuffer to draw on: every GOP
// handle's current mode through choose_framebuffer. The handle buffer goes back to the
// pool before it returns.
inline std::expected<framebuffer, display_absent> locate_framebuffer(boot_services& bs) noexcept {
  void** handles = nullptr;
  std::uint64_t count = 0;
  if (bs.locate_handle_buffer(boot_services::by_protocol, &graphics_output_protocol, &count,
                              &handles) != success ||
      handles == nullptr)
    return std::unexpected(display_absent::no_gop);
  gop_candidate found[max_gop_handles];
  std::size_t n = 0;
  for (std::uint64_t i = 0; i < count && n < max_gop_handles; ++i) {
    void* gop = nullptr;
    if (bs.handle_protocol(handles[i], &graphics_output_protocol, &gop) != success || !gop)
      continue;
    void* console = nullptr;
    const bool is_console =
        bs.handle_protocol(handles[i], &console_out_device, &console) == success;
    found[n++] = {static_cast<graphics_output*>(gop)->mode, is_console};
  }
  (void)bs.free_pool(handles);
  struct list {
    const gop_candidate* first;
    const gop_candidate* last;
    [[nodiscard]] const gop_candidate* begin() const noexcept { return first; }
    [[nodiscard]] const gop_candidate* end() const noexcept { return last; }
  };
  return choose_framebuffer(list{found, found + n});
}

// Keeps [fb.base, fb.base + fb.size) (the span drawn) out of conventional memory: allocates it at
// its address as reserved memory, so the memory map after ExitBootServices never lists it as free
// and no allocator is given it. A framebuffer in device memory (a PCI BAR, as QEMU's VGA) or
// already reserved (ramfb) is not conventional, and the call fails harmlessly.
inline void reserve_framebuffer(boot_services& bs, const framebuffer& fb) noexcept {
  std::uint64_t at = fb.base & ~std::uint64_t{0xfff};
  const std::uint64_t pages = (fb.base + fb.size - at + 0xfff) >> 12;
  (void)bs.allocate_pages(boot_services::allocate_address, reserved, pages, &at);
}

} // namespace vtr::uefi
