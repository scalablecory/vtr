// What guest::run (guest.hpp) knows of the devices and of the program that it was given, without
// their types.
#pragma once

#include <optional>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::hyperv::detail {

// One device. Each function may be null: the device has nothing of the kind.
struct guest_device {
  void* device = nullptr;
  task<void> (*keep)(void*, io::cancel_token) = nullptr; // its own work, until it is asked to stop
  // Gives its memory back. May be called again, and before the device is started.
  task<void> (*stop)(void*) = nullptr;
  bool (*silent)(void*) noexcept = nullptr; // whether it waits in vain for the host
  // A stop() whose frames were taken before the program began: for when the bus is left.
  task<void> last_stop = {};
};

template <class Stopping>
task<void> finish(Stopping stopping) {
  (void)co_await std::move(stopping);
}
// Both frames are taken here.
template <class Device>
task<void> stop_device(Device& device) {
  return finish(device.stop());
}

template <class Device>
guest_device as_guest_device(Device& device) noexcept {
  guest_device out{.device = __builtin_addressof(device)};
  if constexpr (requires(io::cancel_token stop) { device.keep(stop); })
    out.keep = [](void* self, io::cancel_token stop) {
      return static_cast<Device*>(self)->keep(stop);
    };
  if constexpr (requires { stop_device(device), device.stop(); })
    out.stop = [](void* self) { return stop_device(*static_cast<Device*>(self)); };
  if constexpr (requires { device.host_silent(); })
    out.silent = [](void* self) noexcept { return static_cast<Device*>(self)->host_silent(); };
  return out;
}

// What the program returned, until run() returns it.
template <class T>
struct program_result {
  std::optional<T> value;
  T take() { return std::move(*value); }
};
template <>
struct program_result<void> {
  void take() const noexcept {}
};

template <class T>
task<void> keep_result(task<T> program, program_result<T>& out_result) {
  out_result.value.emplace(co_await std::move(program));
}
inline task<void> keep_result(task<void> program, program_result<void>&) { return program; }

} // namespace vtr::hyperv::detail
