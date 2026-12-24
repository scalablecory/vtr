// Why a DWC2 controller does not start, in words.
#pragma once

#include <vtr/dwc2/dwc2.hpp>

// guide: why
inline const char* why(vtr::dwc2::init_error error) {
  switch (error) {
  case vtr::dwc2::init_error::no_device:
    return "no controller that this driver knows is at this address, or it has no power";
  case vtr::dwc2::init_error::unsupported:
    return "a controller that cannot fetch data from memory";
  case vtr::dwc2::init_error::reset_timeout:
    return "it does not come out of its reset";
  case vtr::dwc2::init_error::mode_timeout:
    return "it does not become a host";
  case vtr::dwc2::init_error::no_memory:
    return "it cannot reach the driver's memory";
  }
  return "";
}
// guide: end
