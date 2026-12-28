// The bodies of screen.hpp's screen. Its declaration and contracts are in `../screen.hpp`, which
// includes this file at its end.
#pragma once

#include <vtr/raspberry_pi/screen.hpp>

namespace vtr::raspberry_pi {

namespace detail {

[[noreturn, gnu::cold, gnu::noinline]] inline void raise_screen(const bcm2835::fb_failure& why) {
  if (why.what == bcm2835::fb_error::firmware)
    raise_firmware(why.firmware);
  const auto code = static_cast<screen_error>(why.what);
  if (to_errc(code) == vtr::errc::unsupported)
    vtr::raise<vtr::invalid_argument>(code);
  vtr::raise<vtr::io_failure>(code);
}

// The picture, in the order of colors that the firmware has: one that keeps to its own is asked
// for that.
template <class Firmware>
std::expected<bcm2835::fb_info, bcm2835::fb_failure>
ask_for_picture(Firmware& firmware, std::uint32_t width, std::uint32_t height,
                const bcm2835::fb_window& where) noexcept {
  bcm2835::fb_request request{.width = width, .height = height};
  auto got = bcm2835::allocate_framebuffer(firmware, request, where);
  if (!got && got.error().what == bcm2835::fb_error::not_as_asked) {
    request.order = bcm2835::pixel_order::bgr;
    got = bcm2835::allocate_framebuffer(firmware, request, where);
  }
  if (got && got->pitch % sizeof(std::uint32_t) != 0) {
    (void)bcm2835::release_framebuffer(firmware);
    return std::unexpected(bcm2835::fb_failure{bcm2835::fb_error::bad_layout, {}});
  }
  return got;
}

} // namespace detail

template <std::uint32_t Width, std::uint32_t Height>
template <class Computer>
void screen<Width, Height>::start_on(Computer& computer) {
  view_ = {};
  (void)computer.check();
  auto& firmware = computer.firmware();
  const auto memory = firmware.arm_memory();
  if (!memory)
    detail::raise_firmware(memory.error());
  const auto its_own = firmware.use(words_);
  if (!its_own)
    detail::raise_firmware(its_own.error());
  const auto got = detail::ask_for_picture(
      firmware, Width, Height,
      {.arm_memory_end = std::uint64_t{memory->base} + memory->size, .peripherals = pi3.registers});
  void* at = nullptr;
  if (got) {
    at = const_cast<void*>(computer.start_up_facts().map_screen(got->phys, got->size));
    if (at == nullptr)
      (void)bcm2835::release_framebuffer(firmware);
  }
  // After a question that was not answered this object's words stay with the connection.
  (void)firmware.use(*its_own);
  if (!got)
    detail::raise_screen(got.error());
  if (at == nullptr)
    vtr::raise<vtr::invalid_argument>(start_up_error::no_screen);
  constexpr std::uint32_t dot = sizeof(std::uint32_t);
  view_ = {static_cast<std::byte*>(at), Width, Height, got->pitch / dot,
           got->order == bcm2835::pixel_order::rgb ? text_grid::rgbx_8888 : text_grid::bgrx_8888};
  for (std::uint32_t line = 0; line < Height; ++line)
    __builtin_memset(view_.base + std::size_t{line} * got->pitch, 0, std::size_t{Width} * dot);
}

} // namespace vtr::raspberry_pi
