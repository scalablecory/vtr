// A page of text at the HDMI socket of a Raspberry Pi, as one object (decision 0273):
//
//   static pi::text_screen<640, 360> screen(computer);
//   screen.start();
//   auto& page = screen.page();
//   page.write("Good morning", {text_grid::color::white});
//   page.paint();
//
// The page is a text_grid::grid (<vtr/text_grid/grid.hpp>): a status line, and under it a log that
// scrolls. 640 by 360 has 80 characters in each of 22 lines, 1280 by 720 160 in 45. write() and
// status() change the page in memory, and paint() draws what has changed. For pictures there is
// pi::screen (screen.hpp), which this holds.
//
// It allocates nothing: a character takes two bytes in the object. It is static, as the screen in
// it. It has run in QEMU and on the simulated Pi, and on no real one yet.
#pragma once

#include <array>
#include <concepts>
#include <cstdint>
#include <optional>
#include <vtr/core/panic.hpp>
#include <vtr/raspberry_pi/screen.hpp>
#include <vtr/text_grid/grid.hpp>

namespace vtr::raspberry_pi {

// The page (above), on a picture of Width by Height dots.
template <std::uint32_t Width, std::uint32_t Height>
class text_screen {
  using picture = raspberry_pi::screen<Width, Height>;
  static_assert(picture::cells != 0, "the picture is too small for a page of text");

public:
  // `computer` is a pi::computer, which outlives it.
  template <class Computer>
    requires(!std::same_as<Computer, text_screen>)
  explicit text_screen(Computer& computer) noexcept : screen_(computer) {}
  text_screen(const text_screen&) = delete;
  text_screen& operator=(const text_screen&) = delete;

  // Has the firmware make the picture, and begins an empty page: another start() too.
  // Throws: as screen::start(). There is no page() then.
  void start() {
    page_.reset(); // the picture that it drew into may be gone
    screen_.start();
    page_.emplace(screen_.view(), cells_);
  }

  // The page. It stays where it is. Panics before start(), and after one that failed.
  [[nodiscard]] text_grid::grid& page() noexcept {
    if (!page_)
      vtr::panic("pi::text_screen: page() before start()");
    return *page_;
  }

private:
  picture screen_;
  std::array<text_grid::cell, picture::cells> cells_{};
  std::optional<text_grid::grid> page_{};
};

} // namespace vtr::raspberry_pi
