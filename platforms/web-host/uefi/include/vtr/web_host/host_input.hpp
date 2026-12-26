// The UEFI host's input tap (delivery.hpp's web_host::input_tap): in an image with the event
// log (vtr_app's EVENT_LOG, which defines VTR_WEB_HOST_EVENT_LOG), the receive loop calls it
// after each frame its stack took (uefi.hpp's main_task, found_nic.hpp's virtio_task), and
// the event log's part listens to it for the acknowledgments of its requests' responses
// (host_log.hpp) once a loop is given it: a loop that is not (Hyper-V's netvsc) leaves the
// ends unacknowledged, so the part never waits for them. The part is built with the
// services, before main_task starts the loop, so whichever of the two comes second connects
// them (listen_host_input, pass_host_input). An image without the event log neither calls
// nor names it.
#pragma once

#include <vtr/web_host/delivery.hpp>

namespace vtr::web::uefi_host {

// The image's one tap, whether a receive loop calls it, and the part waiting to listen.
struct host_input_tap {
  web_host::input_tap tap;
  bool passed = false; // set by the loop's starter (pass_host_input)
  // Set by the event log's part when it comes before the loop (listen_host_input); called
  // with `listener` once a loop is given the tap.
  void (*listen)(void* listener, web_host::input_tap& tap) noexcept = nullptr;
  void* listener = nullptr;
};

// The image's tap: constant-initialized, alive for as long as the receive loop runs.
inline host_input_tap& host_input() noexcept {
  static constinit host_input_tap input;
  return input;
}

// What a receive loop is given as its `after` (net::receive_loop): the tap, marked passed,
// with a part that asked to listen before it connected now.
inline web_host::input_tap::ref pass_host_input() noexcept {
  host_input_tap& input = host_input();
  input.passed = true;
  if (input.listen != nullptr)
    input.listen(input.listener, input.tap);
  return {&input.tap};
}

// Connects `deliveries` to the tap: now when a loop calls it, else when one is given it.
// `deliveries` outlives the loop (the part lives with the services).
template <class Deliveries>
void listen_host_input(Deliveries& deliveries) noexcept {
  host_input_tap& input = host_input();
  if (input.passed) {
    deliveries.listen_to(input.tap);
    return;
  }
  input.listener = &deliveries;
  input.listen = [](void* listener, web_host::input_tap& tap) noexcept {
    static_cast<Deliveries*>(listener)->listen_to(tap);
  };
}

} // namespace vtr::web::uefi_host
