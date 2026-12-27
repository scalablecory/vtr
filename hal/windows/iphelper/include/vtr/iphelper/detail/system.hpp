// The Windows functions of name_settings_watch that a test replaces: it may change no setting,
// so it makes the change up (vtr/iphelper/testing/made_up_registry.hpp).
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>

#include <windows.h>

namespace vtr::iphelper::detail {

// Windows' own, unless a test has put others in their place.
struct system_functions {
  decltype(&::RegOpenKeyExW) open_key = &::RegOpenKeyExW;
  decltype(&::RegNotifyChangeKeyValue) notify_change = &::RegNotifyChangeKeyValue;
};
// The ones in use. A test changes them while no watch exists.
system_functions& functions() noexcept;

} // namespace vtr::iphelper::detail
