// An endpoint that starts later than its doorbell, a fault of the register model
// (sim_xhci.hpp). Written from what Linux records about real controllers, not from the
// driver or the specification (drivers/usb/host/xhci-ring.c, xhci_handle_cmd_stop_ep, its
// comments, and commits fd9d55d190c0 and 42b758137601, whose controllers are NEC's
// uPD720200 and ASMedia's ASM3142; read as a description, nothing copied):
//  - a doorbell on a Stopped endpoint starts it only tens of microseconds to some
//    milliseconds later; until then its context still says Stopped;
//  - a Stop Endpoint in that time fails with Context State Error and does not end the
//    restart: the endpoint then runs its transfer;
//  - the context may say Running by the time the failure is looked at (`at_failed_stop`);
//  - a defective controller may never start it (`never`).
// Time is the model's step(). Not for images.
#pragma once

#include <map>
#include <utility>

namespace vtr::xhci::testing {

// The fault (above), and the endpoints that wait for their start.
struct late_start {
  static constexpr unsigned never = ~0u;
  bool on = false;             // doorbells on Stopped endpoints start them late
  unsigned steps = never;      // this many steps after the doorbell
  bool at_failed_stop = false; // or right after the next Stop Endpoint that fails

  // A doorbell on the Stopped endpoint (slot, DCI): true if it stays Stopped for now.
  bool holds(unsigned id, unsigned dci) {
    if (!on)
      return false;
    pending_.try_emplace({id, dci}, steps);
    return true;
  }
  // A Stop Endpoint failed on it: true if it starts now.
  bool starts_after_stop(unsigned id, unsigned dci) {
    return at_failed_stop && pending_.erase({id, dci}) != 0;
  }
  // One step: `start(id, dci)` for each endpoint whose time has come.
  template <class F>
  void step(F start) {
    for (auto it = pending_.begin(); it != pending_.end();) {
      if (it->second == never || it->second-- != 0) {
        ++it;
        continue;
      }
      const auto at = it->first;
      it = pending_.erase(it);
      start(at.first, at.second);
    }
  }
  void forget(unsigned id) {
    std::erase_if(pending_, [&](const auto& e) { return e.first.first == id; });
  }
  void reset() { pending_.clear(); }

private:
  std::map<std::pair<unsigned, unsigned>, unsigned> pending_;
};

} // namespace vtr::xhci::testing
