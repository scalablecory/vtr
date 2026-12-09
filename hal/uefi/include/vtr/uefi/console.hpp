// The firmware console (ConOut, EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL) as a machine::console:
// usable from the image's entry until ExitBootServices, after which the protocol is gone.
// Text is ASCII: other bytes print as '?', and '\n' becomes "\r\n".
#pragma once

#include <cstddef>
#include <string_view>
#include <vtr/machine/machine.hpp>
#include <vtr/uefi/uefi.hpp>

namespace vtr::uefi {

class firmware_console {
public:
  explicit firmware_console(simple_text_output* out) noexcept : out_(out) {}

  void write(std::string_view s) noexcept {
    if (!out_)
      return;
    char16_t buf[chunk + 2];
    std::size_t n = 0;
    for (const char c : s) {
      if (c == '\n')
        buf[n++] = u'\r';
      const auto b = static_cast<unsigned char>(c);
      buf[n++] = b < 0x80 ? static_cast<char16_t>(b) : u'?';
      if (n >= chunk)
        flush(buf, n);
    }
    flush(buf, n);
  }

private:
  static constexpr std::size_t chunk = 62; // two below the buffer: a "\r\n" pair fits
  void flush(char16_t* buf, std::size_t& n) noexcept {
    if (n == 0)
      return;
    buf[n] = u'\0';
    (void)out_->output_string(out_, buf); // a console that cannot write drops the text
    n = 0;
  }
  simple_text_output* out_;
};
static_assert(machine::console<firmware_console>);

} // namespace vtr::uefi
