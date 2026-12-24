// Why a device tree was refused (devicetree.hpp), and that in words.
#pragma once

#include <cstdint>

namespace vtr::devicetree {

// The first thing that `blob::parse` found wrong.
enum class error : std::uint8_t {
  too_short,   // smaller than the header, or than totalsize says
  bad_magic,   // not 0xd00dfeed
  bad_version, // last compatible version above 17, or version below 16
  bad_layout,  // a block outside the blob, misaligned or overlapping the header
  bad_token,   // an unknown or misplaced token, or a truncated one
  bad_name,    // a node name or property name not NUL-terminated inside its block
  too_deep,    // nesting past max_depth
  unbalanced,  // END_NODE without BEGIN_NODE, or a node left open at FDT_END
};

// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::too_short:
    return "the device tree ends too early";
  case error::bad_magic:
    return "this is not a device tree";
  case error::bad_version:
    return "a version of the device tree format that this program cannot read";
  case error::bad_layout:
    return "the device tree is damaged: a part of it lies outside the whole";
  case error::bad_token:
    return "the device tree is damaged: neither a node nor a property where one must be";
  case error::bad_name:
    return "the device tree is damaged: a name in it has no end";
  case error::too_deep:
    return "the device tree has more nodes inside each other than this program can follow";
  case error::unbalanced:
    return "the device tree is damaged: a node in it has no beginning or no end";
  }
  return "unknown error";
}

} // namespace vtr::devicetree
