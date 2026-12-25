// Where a device is plugged in, and what it is, in words for a person.
//
//   print("%s in %s\n", usb::name_of(device, configuration), usb::text(at).c_str());
//   // a keyboard in socket 1 of the hub in socket 3
//
// A `socket` is the way to a device from the controller on, not its address: it is the same after
// the hub was pulled out and plugged in again. The numbers are the controller's and the hubs' own.
// No PC prints them on its case, and a socket of USB 3 has two of them, one for each speed.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/usb/enumerate.hpp>

namespace vtr::usb {

// The most sockets on a way: one of the controller, and one of each of five hubs in a row
// (USB 2.0 4.1.1).
inline constexpr std::size_t most_sockets = 6;

// The sockets from the controller's on, each from 1; 0 after the last.
struct socket {
  std::array<std::uint8_t, most_sockets> way{};

  // How many there are: 1 for a socket of the controller itself.
  [[nodiscard]] constexpr std::size_t depth() const noexcept {
    std::size_t n = 0;
    while (n < way.size() && way[n] != 0)
      ++n;
    return n;
  }
  // Socket `port` of the hub that is plugged in here. depth() is less than most_sockets.
  [[nodiscard]] constexpr socket behind(std::uint8_t port) const noexcept {
    socket next = *this;
    next.way[depth()] = port;
    return next;
  }
  friend constexpr bool operator==(const socket&, const socket&) = default;
};

// A socket in words, in a buffer of its own.
class socket_text {
public:
  explicit socket_text(socket at) noexcept;
  [[nodiscard]] const char* c_str() const noexcept { return text_.data(); }

private:
  // "socket 255", then " of the hub in socket 255" for each hub, and the end.
  std::array<char, 10 + (25 * (most_sockets - 1)) + 1> text_{};
};
// "socket 1 of the hub in socket 3".
[[nodiscard]] inline socket_text text(socket at) noexcept { return socket_text(at); }

// What kind of device it is, "a keyboard" for example, by its first configuration as
// read_configuration gives it; "a device" for a kind that has no name here. One that is several
// things has the name of the first of them, but a keyboard is always one: a mouse, sound or
// storage may be in it.
[[nodiscard]] const char* name_of(const device& found,
                                  std::span<const std::byte> configuration) noexcept;

} // namespace vtr::usb

#include <vtr/usb/detail/socket_impl.hpp> // IWYU pragma: export
