// Test helpers: frame one line and split it into address and fields.
#pragma once

#include <array>
#include <cstddef>
#include <memory>
#include <string_view>
#include <vtr/nmea/nmea.hpp>

namespace nmea_test {

// Holds the framer whose buffer the parsed views point into.
struct line {
  vtr::nmea::basic_framer<256> framer;
  vtr::nmea::sentence s;
  vtr::nmea::decoded<vtr::nmea::parsed> p = std::unexpected(vtr::nmea::decode_error{});
  bool framed = false;

  explicit line(std::string_view text) noexcept {
    while (!text.empty()) {
      const auto r = framer.feed(text);
      text.remove_prefix(r.consumed);
      if (r.what == vtr::nmea::event::sentence) {
        framed = true;
        s = framer.current();
        p = vtr::nmea::parse(s);
        return;
      }
    }
  }
  const vtr::nmea::parsed& operator*() const noexcept { return *p; }
};

// Frames `text` into storage that outlives the call (the last four lines are kept), so
// the string views a decoder returns stay valid while a test checks them.
inline line& keep(std::string_view text) {
  static std::array<std::unique_ptr<line>, 4> ring;
  static std::size_t next = 0;
  auto& slot = ring[next++ % ring.size()];
  slot = std::make_unique<line>(text);
  return *slot;
}

// Decodes one line with `f`; the error {bad_address, 0xee} means it did not frame or parse.
template <class T, class F>
vtr::nmea::decoded<T> decode(std::string_view text, F f) {
  line& l = keep(text);
  if (!l.framed || !l.p)
    return std::unexpected(vtr::nmea::decode_error{vtr::nmea::errc::bad_address, 0xee});
  return f(*l.p);
}

} // namespace nmea_test
