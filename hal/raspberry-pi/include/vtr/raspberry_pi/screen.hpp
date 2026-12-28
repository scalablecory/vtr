// The screen at the HDMI socket of a Raspberry Pi, as one object (decision 0273):
//
//   static pi::screen<640, 360> screen(computer);
//   screen.start();
//   static std::array<text_grid::cell, screen.cells> cells;
//   static text_grid::grid page(screen.view(), cells);
//
// The firmware makes the picture as large as the display, whatever its size: 640 by 360 gives
// large characters, 1280 by 720 four times as many. What draws into memory draws on view():
// text-grid, and canvas through its base, stride and format. A dot is four bytes. Which of them is
// red, and how far apart two lines are, is what the firmware has answered.
//
// The start is no coroutine: it holds the core while the firmware answers a few questions
// (board.hpp). It allocates nothing of the program's; the picture lies in the firmware's memory,
// and stays when the object ends. The object is static, as every part whose memory a device may
// still write: here the firmware, when it did not answer.
//
// It has run in QEMU and on the simulated Pi, and on no real one yet.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <vtr/bcm2835/framebuffer.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/machine/dma_lines.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/seat.hpp>
#include <vtr/text_grid/grid.hpp>

namespace vtr::raspberry_pi {

// Why there is no picture, though the firmware answers: a bcm2835::fb_error.
enum class screen_error : std::uint8_t {};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(screen_error why) noexcept {
  return bcm2835::describe(static_cast<bcm2835::fb_error>(why));
}
// unsupported for a picture that there cannot be, io_failure for an answer that makes no sense.
constexpr vtr::errc to_errc(screen_error why) noexcept {
  switch (static_cast<bcm2835::fb_error>(why)) {
  case bcm2835::fb_error::invalid_argument:
  case bcm2835::fb_error::not_as_asked:
  case bcm2835::fb_error::no_memory:
    return vtr::errc::unsupported;
  case bcm2835::fb_error::firmware:
  case bcm2835::fb_error::bad_layout:
  case bcm2835::fb_error::overlaps_arm_memory:
  case bcm2835::fb_error::overlaps_registers:
    break;
  }
  return vtr::errc::io_failure;
}
inline constexpr vtr::error_domain screen_error_domain{
    "raspberry-pi screen",
    [](std::uint16_t why) noexcept { return describe(static_cast<screen_error>(why)); }};
constexpr const vtr::error_domain& domain_of(screen_error) noexcept { return screen_error_domain; }

namespace detail {
// The cells of a text grid on a picture of this size: they do not depend on where it is.
consteval std::size_t cells_of(std::uint32_t width, std::uint32_t height) {
  std::byte anywhere{};
  return text_grid::cells_needed({&anywhere, width, height, width, text_grid::rgbx_8888});
}
} // namespace detail

// The screen (above), with a picture of Width by Height dots.
template <std::uint32_t Width, std::uint32_t Height>
class screen {
public:
  static constexpr std::uint32_t width = Width, height = Height;
  // How many cells a text_grid::grid on it needs.
  static constexpr std::size_t cells = detail::cells_of(Width, Height);

  // `computer` is a pi::computer, which outlives it.
  template <class Computer>
    requires(!std::same_as<Computer, screen>)
  explicit screen(Computer& computer) noexcept
      : computer_(&computer),
        start_on_([](screen& self) { self.start_on(*static_cast<Computer*>(self.computer_)); }) {}
  screen(const screen&) = delete;
  screen& operator=(const screen&) = delete;

  // Has the firmware make the picture, black, and maps its memory. Another start() makes a new one,
  // and view() may be elsewhere then.
  // Throws: as board::check(); `invalid_argument` (unsupported) for a size that the firmware does
  // not set up or has no memory for, and where the start-up cannot map that; `io_failure`
  // (io_failure) for a picture that lies in the program's memory or among the registers, or cannot
  // hold its lines.
  void start() { start_on_(*this); }

  // The picture. Empty before start().
  [[nodiscard]] const text_grid::framebuffer_view& view() const noexcept { return view_; }

private:
  template <class Computer>
  void start_on(Computer& computer);

  void* computer_;
  void (*start_on_)(screen&);
  text_grid::framebuffer_view view_{};
  // The question for a picture, which is longer than the others: the firmware's too, for good.
  alignas(machine::dma_line_bytes) std::array<std::uint32_t, 48> words_{};
};

} // namespace vtr::raspberry_pi

#include <vtr/raspberry_pi/detail/screen_impl.hpp> // IWYU pragma: export
