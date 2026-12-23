// The clock the UEFI host's machine runs on: the platform's own. An image whose clock depends
// on what it finds at boot has another file of this name, whose directory comes before this
// one's on its include path (hyperv/found/include, decision 0208). Either declares
//
//   machine_clock   default constructible, `time::instant now()`; one, which lives as the image
//   clock_of(c)     the clock_ref everything but a NIC's start reads it through
#pragma once

#include <vtr/platform/platform.hpp>
#include <vtr/time/time.hpp>

namespace vtr::web::uefi_host {

using machine_clock = platform::clock;
inline time::clock_ref clock_of(machine_clock& clock) noexcept { return time::clock_ref(clock); }

} // namespace vtr::web::uefi_host
