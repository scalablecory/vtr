// A framebuffer from the firmware, through the property channel's framebuffer tags (the
// firmware's "Mailbox property interface", 0x0004xxxx): the geometry, depth and pixel
// order asked for and the allocation in one message (the firmware applies a message's
// settings together, and allocates for them), then the pitch it chose.
//
// The answer is untrusted input. parse_framebuffer (fuzzed by bcm2835_firmware_fuzz) checks every
// tag was answered at its full length, that the geometry, depth, order and panning offset are what
// was asked (a firmware clamps a size it cannot show: the caller's drawing would then run past the
// lines), that the buffer is not empty, that the pitch holds a line and the size holds every line
// of the virtual screen, that the buffer lies in the VideoCore's 1 GiB at the alignment asked for,
// and that it overlaps neither the ARM's memory (the platform's own RAM) nor the peripherals,
// whose registers cover the end of that 1 GiB on a BCM2835 to BCM2837 (`fb_window`). A
// framebuffer the firmware allocated but that fails a check, or whose message has another tag
// unanswered, is released before the error is returned.
//
// Addresses: the firmware answers a bus address, whose bits 31:30 choose the VideoCore's
// cache alias of the same SDRAM (BCM2835 ARM Peripherals 1.2.4); the ARM's physical
// address is the low 30 bits. QEMU answers the physical address itself.
#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <vtr/bcm2835/firmware.hpp>

namespace vtr::bcm2835 {

enum class pixel_order : std::uint8_t { bgr = 0, rgb = 1 };

struct fb_request {
  std::uint32_t width = 0, height = 0;
  std::uint32_t virtual_width = 0, virtual_height = 0; // 0: the same as the physical size
  std::uint32_t depth = 32;                            // bits a pixel: 8, 16, 24 or 32
  pixel_order order = pixel_order::rgb;
  std::uint32_t alignment = 4096; // of the buffer, in bytes (a power of two)
};

// Where a framebuffer may lie, as the ARM's physical addresses: from the end of the ARM's
// memory to the first peripheral register. Both depend on the board and have no default: the
// device tree has them (the /memory node, and /soc's `ranges`: 0x3f000000 on a BCM2837).
struct fb_window {
  std::uint64_t arm_memory_end;
  std::uint64_t peripherals;
};

struct fb_info {
  std::uint32_t width = 0, height = 0, virtual_width = 0, virtual_height = 0;
  std::uint32_t depth = 0, pitch = 0;
  pixel_order order = pixel_order::rgb;
  std::uint32_t bus_address = 0, size = 0;
  std::uint64_t phys = 0; // the ARM's physical address of the first pixel

  // The byte offset of pixel (x, y) of the virtual screen.
  [[nodiscard]] constexpr std::uint64_t offset(std::uint32_t x, std::uint32_t y) const noexcept {
    return std::uint64_t{y} * pitch + std::uint64_t{x} * (depth / 8);
  }
  // An 8-bit-a-channel colour as this framebuffer's pixel value (in its low depth bits):
  // RGB order keeps red in the low byte, BGR blue; 16 bits is 5-6-5 with red high in RGB
  // order. At 8 bits a pixel the value is a palette index: the red channel.
  [[nodiscard]] constexpr std::uint32_t pixel(std::uint8_t r, std::uint8_t g,
                                              std::uint8_t b) const noexcept {
    const std::uint32_t lo = order == pixel_order::rgb ? r : b;
    const std::uint32_t hi = order == pixel_order::rgb ? b : r;
    switch (depth) {
    case 16:
      return ((lo >> 3) << 11) | ((std::uint32_t{g} >> 2) << 5) | (hi >> 3);
    case 24:
    case 32:
      return lo | (std::uint32_t{g} << 8) | (hi << 16);
    default:
      return r;
    }
  }
};

enum class fb_error : std::uint8_t {
  invalid_argument,    // the request: a size of 0 or over fb_max_dimension, a virtual
                       // screen smaller than the physical one, a depth not 8/16/24/32, an
                       // alignment not a power of two
  firmware,            // the call failed (fb_failure::firmware says how)
  not_as_asked,        // the firmware set another size, depth, order or offset
  no_memory,           // it answered no buffer (address or size 0)
  bad_layout,          // the pitch or size cannot hold the screen, it lies past 1 GiB, or
                       // it is not aligned as asked
  overlaps_arm_memory, // the buffer lies in the ARM's memory
  overlaps_registers,  // it reaches into the peripherals
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(fb_error why) noexcept {
  switch (why) {
  case fb_error::invalid_argument:
    return "there is no screen of this size or with so many bits for a dot";
  case fb_error::firmware:
    return "the firmware was asked for a screen and failed";
  case fb_error::not_as_asked:
    return "the firmware set up another screen than asked: try the display's own size";
  case fb_error::no_memory:
    return "the firmware has no memory for the screen: give it more, or ask for a smaller one";
  case fb_error::bad_layout:
    return "the firmware's memory for the screen cannot hold it";
  case fb_error::overlaps_arm_memory:
    return "the firmware put the screen into the program's own memory";
  case fb_error::overlaps_registers:
    return "the firmware put the screen where the devices are";
  }
  return "unknown error";
}

struct fb_failure {
  fb_error what = fb_error::firmware;
  firmware_error firmware{firmware_error::kind::mailbox, 0}; // when what == firmware
  friend bool operator==(const fb_failure&, const fb_failure&) = default;
};

// The firmware's own reason where it has one.
[[nodiscard]] constexpr const char* describe(const fb_failure& why) noexcept {
  return why.what == fb_error::firmware ? describe(why.firmware) : describe(why.what);
}

inline constexpr std::uint32_t fb_max_dimension = 8192;

// The request as tags into `b` (begin() has cleared it). False if the buffer is too small.
inline bool add_framebuffer_tags(property_buffer& b, const fb_request& q) noexcept {
  const std::uint32_t vw = q.virtual_width ? q.virtual_width : q.width;
  const std::uint32_t vh = q.virtual_height ? q.virtual_height : q.height;
  const std::uint32_t phys[] = {q.width, q.height}, virt[] = {vw, vh}, depth[] = {q.depth},
                      order[] = {static_cast<std::uint32_t>(q.order)}, offset[] = {0, 0},
                      align[] = {q.alignment};
  return b.add(tag::fb_set_physical_size, phys, 2) && b.add(tag::fb_set_virtual_size, virt, 2) &&
         b.add(tag::fb_set_depth, depth, 1) && b.add(tag::fb_set_pixel_order, order, 1) &&
         b.add(tag::fb_set_virtual_offset, offset, 2) && b.add(tag::fb_allocate, align, 2) &&
         b.add(tag::fb_pitch, {}, 1);
}

[[nodiscard]] constexpr bool valid_request(const fb_request& q) noexcept {
  const std::uint32_t vw = q.virtual_width ? q.virtual_width : q.width;
  const std::uint32_t vh = q.virtual_height ? q.virtual_height : q.height;
  return q.width != 0 && q.height != 0 && q.width <= fb_max_dimension &&
         q.height <= fb_max_dimension && vw >= q.width && vh >= q.height &&
         vw <= fb_max_dimension && vh <= fb_max_dimension &&
         (q.depth == 8 || q.depth == 16 || q.depth == 24 || q.depth == 32) && q.alignment != 0 &&
         (q.alignment & (q.alignment - 1)) == 0 &&
         (q.order == pixel_order::bgr || q.order == pixel_order::rgb);
}

// The firmware's answer (the property buffer's words after the call) to the tags
// add_framebuffer_tags wrote for `q`, checked as the top of this file says; the buffer must
// lie inside `window`. Only `words` is read.
inline std::expected<fb_info, fb_failure> parse_framebuffer(std::span<const std::uint32_t> words,
                                                            const fb_request& q,
                                                            const fb_window& window) noexcept {
  const auto fail = [](fb_error e) { return std::unexpected(fb_failure{e, {}}); };
  const auto get = [&](std::uint32_t id, std::size_t n) {
    return property_buffer::find_in(words, id, n);
  };
  const auto phys = get(tag::fb_set_physical_size, 2), virt = get(tag::fb_set_virtual_size, 2),
             depth = get(tag::fb_set_depth, 1), order = get(tag::fb_set_pixel_order, 1),
             offset = get(tag::fb_set_virtual_offset, 2), alloc = get(tag::fb_allocate, 2),
             pitch = get(tag::fb_pitch, 1);
  for (const auto* t : {&phys, &virt, &depth, &order, &offset, &alloc, &pitch})
    if (!*t)
      return std::unexpected(fb_failure{fb_error::firmware, firmware_error::of(t->error())});
  fb_info i;
  i.width = (*phys)[0];
  i.height = (*phys)[1];
  i.virtual_width = (*virt)[0];
  i.virtual_height = (*virt)[1];
  i.depth = (*depth)[0];
  i.order = static_cast<pixel_order>((*order)[0] & 1u);
  i.bus_address = (*alloc)[0];
  i.size = (*alloc)[1];
  i.pitch = (*pitch)[0];
  const std::uint32_t vw = q.virtual_width ? q.virtual_width : q.width;
  const std::uint32_t vh = q.virtual_height ? q.virtual_height : q.height;
  if (i.width != q.width || i.height != q.height || i.virtual_width != vw ||
      i.virtual_height != vh || i.depth != q.depth ||
      (*order)[0] != static_cast<std::uint32_t>(q.order) || (*offset)[0] != 0 || (*offset)[1] != 0)
    return fail(fb_error::not_as_asked);
  if (i.bus_address == 0 || i.size == 0)
    return fail(fb_error::no_memory);
  i.phys = i.bus_address & 0x3fffffffu;
  const std::uint64_t line = std::uint64_t{i.virtual_width} * (i.depth / 8);
  if (i.pitch < line || std::uint64_t{i.pitch} * i.virtual_height > i.size ||
      i.phys + i.size > (std::uint64_t{1} << 30) || (i.phys & (q.alignment - 1)) != 0)
    return fail(fb_error::bad_layout);
  if (i.phys < window.arm_memory_end)
    return fail(fb_error::overlaps_arm_memory);
  if (i.phys + i.size > window.peripherals)
    return fail(fb_error::overlaps_registers);
  return i;
}

// Gives the framebuffer back to the firmware.
template <regs::bus B, class Memory, class Clock>
std::expected<void, firmware_error> release_framebuffer(firmware<B, Memory, Clock>& fw) noexcept {
  return fw.query(tag::fb_release, {}, 0).transform([](auto) {});
}

// Asks the firmware for a framebuffer as `q` describes (one message), and checks its
// answer. `window` as parse_framebuffer's. The buffer is the VideoCore's memory: the caller
// maps fb_info::phys (fb_info::size bytes) to draw.
template <regs::bus B, class Memory, class Clock>
std::expected<fb_info, fb_failure> allocate_framebuffer(firmware<B, Memory, Clock>& fw,
                                                        const fb_request& q,
                                                        const fb_window& window) noexcept {
  if (!valid_request(q))
    return std::unexpected(fb_failure{fb_error::invalid_argument, {}});
  auto b = fw.begin();
  if (!b)
    return std::unexpected(fb_failure{fb_error::firmware, b.error()});
  if (!add_framebuffer_tags(**b, q))
    return std::unexpected(
        fb_failure{fb_error::firmware, firmware_error::of(property_error::no_room)});
  if (auto s = fw.send(); !s)
    return std::unexpected(fb_failure{fb_error::firmware, s.error()});
  auto i = parse_framebuffer(fw.buffer().answer(), q, window);
  // Whatever failed, the firmware may hold a buffer if it answered the allocation: give it
  // back. (Its answer to the release does not change the error.)
  if (!i && fw.buffer().find(tag::fb_allocate, 2))
    (void)release_framebuffer(fw);
  return i;
}

// Blanks (true) or unblanks the screen; refused (not_changed) if the firmware's answer
// says otherwise.
template <regs::bus B, class Memory, class Clock>
std::expected<void, firmware_error> blank_framebuffer(firmware<B, Memory, Clock>& fw,
                                                      bool blank) noexcept {
  const std::uint32_t req[] = {blank ? 1u : 0u};
  const auto v = fw.query(tag::fb_blank, req, 1);
  if (!v)
    return std::unexpected(v.error());
  if (((*v)[0] & 1u) != (blank ? 1u : 0u))
    return std::unexpected(firmware_error::of(firmware_refusal::not_changed));
  return {};
}

// Pans the physical screen to (x, y) of the virtual one (double buffering): refused before
// anything is sent when the window would leave the virtual screen, and not_changed when
// the firmware answers another offset.
template <regs::bus B, class Memory, class Clock>
std::expected<void, firmware_error> pan_framebuffer(firmware<B, Memory, Clock>& fw,
                                                    const fb_info& i, std::uint32_t x,
                                                    std::uint32_t y) noexcept {
  if (i.virtual_width < i.width || i.virtual_height < i.height || x > i.virtual_width - i.width ||
      y > i.virtual_height - i.height)
    return std::unexpected(firmware_error::of(firmware_refusal::invalid_argument));
  const std::uint32_t req[] = {x, y};
  const auto v = fw.query(tag::fb_set_virtual_offset, req, 2);
  if (!v)
    return std::unexpected(v.error());
  if ((*v)[0] != x || (*v)[1] != y)
    return std::unexpected(firmware_error::of(firmware_refusal::not_changed));
  return {};
}

// Sets palette entries first .. first + colors.size() - 1 (0x00BBGGRR each) of an 8-bit
// framebuffer: refused before sending past entry 255 or with no colours (or more than the
// buffer holds: no_room), and not_changed when the firmware answers the request invalid.
template <regs::bus B, class Memory, class Clock>
std::expected<void, firmware_error> set_palette(firmware<B, Memory, Clock>& fw, std::uint32_t first,
                                                std::span<const std::uint32_t> colors) noexcept {
  if (colors.empty() || first > 255 || colors.size() > 256 - first)
    return std::unexpected(firmware_error::of(firmware_refusal::invalid_argument));
  auto b = fw.begin();
  if (!b)
    return std::unexpected(b.error());
  // The value: first, count, then the colours. Built in place (no copy of the colours).
  const std::uint32_t head[] = {first, static_cast<std::uint32_t>(colors.size())};
  if (!(*b)->add_split(tag::fb_set_palette, head, colors, 1))
    return std::unexpected(firmware_error::of(property_error::no_room));
  if (auto s = fw.send(); !s)
    return std::unexpected(s.error());
  const auto v = fw.buffer().find(tag::fb_set_palette, 1);
  if (!v)
    return std::unexpected(firmware_error::of(v.error()));
  if ((*v)[0] != 0)
    return std::unexpected(firmware_error::of(firmware_refusal::not_changed));
  return {};
}

} // namespace vtr::bcm2835
