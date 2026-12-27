// What is wrong with a network device, in a sentence for the person at the computer.
#pragma once

#include <array>
#include <cstddef>
#include <string_view>
#include <vtr/desk/error.hpp>

namespace vtr::desk::detail {

// The process that has a TAP device open.
struct holder {
  int process = 0;                // 0: none whose files this user may look at
  std::array<char, 16> program{}; // its name, as Linux keeps it: 15 bytes at most
  bool stopped = false;           // as by Ctrl-Z: it hears `kill` when it goes on
};
// Reads /proc, where each descriptor of a TAP device has a line with the device's name. Takes
// milliseconds, some for each hundred processes.
holder who_has(std::string_view device) noexcept;

// Why Linux refuses to open /dev/net/tun, by the errno of the refusal; and then the device.
error trouble_of(int refusal) noexcept;
error trouble_of_device(int refusal) noexcept;

// A sentence, cut at the room that it has.
struct sentence {
  std::array<char, 384> text{};
  std::size_t length = 0;
  operator std::string_view() const noexcept { return {text.data(), length}; }
};
// Who asks, for the command that cures it: root needs no sudo.
struct asker {
  bool is_root = false;
  int process = 0;
};
// For no_device to no_room. `by`: for taken; its process may be the asker's own.
sentence describe(error why, const char* device, asker who, const holder& by = {}) noexcept;
// For not_allowed, when it is /dev/net/tun that is not to be opened, and not the device.
sentence describe_closed_tun() noexcept;
sentence describe_back(const char* device) noexcept;

} // namespace vtr::desk::detail
