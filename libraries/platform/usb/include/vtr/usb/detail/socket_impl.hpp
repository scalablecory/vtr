// The bodies of usb::socket_text and usb::name_of. Their declarations and contracts are in
// `../socket.hpp`, which includes this file at its end.
#pragma once

#include <vtr/usb/hub.hpp>
#include <vtr/usb/socket.hpp>

namespace vtr::usb {

inline socket_text::socket_text(socket at) noexcept {
  std::size_t end = 0;
  const auto add = [&](const char* words) {
    while (*words != '\0')
      text_[end++] = *words++;
  };
  for (std::size_t left = at.depth(); left != 0; --left) {
    add("socket ");
    const unsigned number = at.way[left - 1];
    if (number >= 100)
      text_[end++] = static_cast<char>('0' + number / 100);
    if (number >= 10)
      text_[end++] = static_cast<char>('0' + number / 10 % 10);
    text_[end++] = static_cast<char>('0' + number % 10);
    if (left > 1)
      add(" of the hub in ");
  }
}

namespace detail {
// The name of what an interface is for, by its class codes (usb.org, "Defined Class Codes"), or
// null.
constexpr const char* interface_name(const interface_descriptor& i) noexcept {
  switch (i.interface_class) {
  case 0x01:
    return "a sound device";
  case 0x02:
    return i.interface_subclass == 0x02 ? "a serial port" : "a network adapter";
  case 0x03:
    return i.interface_protocol == 2 ? "a mouse" : "an input device";
  case 0x06:
    return "a camera";
  case 0x07:
    return "a printer";
  case 0x08:
    return "a USB stick or disk";
  case class_hub:
    return "a hub";
  case 0x0e:
    return "a camera";
  case 0xe0:
    return "a radio adapter";
  default:
    return nullptr;
  }
}
} // namespace detail

inline const char* name_of(const device& found, std::span<const std::byte> configuration) noexcept {
  if (found.descriptor.device_class == class_hub)
    return "a hub";
  const char* name = nullptr;
  descriptor_walker walk(configuration);
  while (const auto one = walk.next()) {
    const auto i = parse_interface(*one);
    if (!i)
      continue;
    if (i->interface_class == 0x03 && i->interface_protocol == 1)
      return "a keyboard";
    if (name == nullptr)
      name = detail::interface_name(*i);
  }
  return name != nullptr ? name : "a device";
}

} // namespace vtr::usb
