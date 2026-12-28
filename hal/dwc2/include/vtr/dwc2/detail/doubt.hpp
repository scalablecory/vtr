// What a read of an interrupt IN endpoint says about the reports before it (decision 0277). One
// rule: a packet is dropped in silence only when the packet before it was surely received on this
// pipe since its last reset. Everything else is a doubt, told until a packet settles it. judge() is
// the only place that writes usb::pipe's `settled` and `in_doubt`.
#pragma once

#include <cstdint>
#include <vtr/usb/host.hpp>

namespace vtr::dwc2::detail {

// How a read ended, as far as the controller knows.
enum class heard : std::uint8_t {
  nothing,   // the device has nothing to report, or was not asked
  packet,    // the one that the pipe waits for
  other_pid, // one with the other data PID, which the controller threw away
  unknown,   // the device may have sent one that nobody has
  halted,    // a STALL: after it the endpoint and the pipe begin again
};

// Notes it on the pipe. True if a packet is lost for sure.
inline bool judge(usb::pipe& p, heard what) noexcept {
  switch (what) {
  case heard::nothing:
    return false;
  case heard::packet:
    p.settled = true;
    p.in_doubt = false;
    return false;
  case heard::other_pid: {
    // After a packet that came it is that one again: the device did not hear that it was taken. A
    // device that never changes its PID sends all others so too, so the next one is not believed.
    const bool again = p.settled;
    p.settled = false;
    p.in_doubt = again;
    return !again;
  }
  case heard::unknown:
    p.settled = false;
    p.in_doubt = true;
    return false;
  case heard::halted:
    p.settled = p.in_doubt = false;
    return false;
  }
  return false;
}

} // namespace vtr::dwc2::detail
