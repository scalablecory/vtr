// The Windows functions of name_settings_watch that a test replaces: it may change no setting,
// so it makes the change up.
#pragma once

#include "select.hpp"

namespace vtr::iphelper {

struct system_functions {
  decltype(&::RegOpenKeyExW) open_key = &::RegOpenKeyExW;
  decltype(&::RegNotifyChangeKeyValue) notify_change = &::RegNotifyChangeKeyValue;
};
system_functions& functions() noexcept;

} // namespace vtr::iphelper
