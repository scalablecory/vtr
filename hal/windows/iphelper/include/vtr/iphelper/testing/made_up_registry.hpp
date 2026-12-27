// For tests of what watches the name servers: a registry whose changes and refusals are made up,
// so that no test changes a setting of the machine. It stands in for Windows in every
// name_settings_watch of the process that is made while it lives, and outlives them.
//
//   const iphelper::testing::made_up_registry windows;
//   iphelper::name_settings_watch watch(bell);
//   made_up_registry::change(0); // the bell rings, on a thread of Windows' pool
//
// Assumed of Windows, and seen by no test: that it sets the event once for each question, and
// answers a question about a removed key with ERROR_KEY_DELETED.
#pragma once

#include <vtr/iphelper/detail/system.hpp>

#include <array>
#include <atomic>
#include <cstddef>

namespace vtr::iphelper::testing {

// One at a time. The keys count in the order in which a watch opens them: IPv4's settings,
// IPv6's, and the policy's.
struct made_up_registry {
  // The events to set at the next change of each key; null: it is not watched now.
  static inline std::array<std::atomic<::HANDLE>, 3> armed{};
  static inline std::atomic<int> asked = 0;               // how often to watch a key
  static inline std::atomic<int> fail_asking_from = 1000; // questions after so many are refused
  static inline int missing = -1;                         // the key that does not exist
  static inline int refused = -1;                         // the key that may not be opened
  static inline ::REGSAM rights = 0;                      // those of all opened keys
  static inline ::DWORD filter = 0;                       // of the last question
  static inline ::BOOL below = FALSE;                     // of the last question
  static inline bool waited = false;                      // some question was not asynchronous

  made_up_registry() noexcept {
    for (auto& each : armed)
      each = nullptr;
    asked = 0;
    fail_asking_from = 1000;
    missing = refused = -1;
    rights = 0;
    waited = false;
    keys = {};
    opened = 0;
    detail::functions() = {&open, &notify};
  }
  made_up_registry(const made_up_registry&) = delete;
  made_up_registry& operator=(const made_up_registry&) = delete;
  ~made_up_registry() { detail::functions() = before; }

  // Something below `key` was written. False when nobody watches it.
  static bool change(std::size_t key) noexcept {
    const ::HANDLE event = armed[key].exchange(nullptr);
    return event != nullptr && ::SetEvent(event) != 0;
  }
  // Before another watch is made: the next key opened is the first again.
  static void begin_again() noexcept { opened = 0; }

private:
  static inline std::array<::HKEY, 3> keys{};
  static inline int opened = 0;
  detail::system_functions before = detail::functions();

  static ::LSTATUS WINAPI open(::HKEY root, ::LPCWSTR, ::DWORD options, ::REGSAM wanted,
                               ::PHKEY out) {
    const int number = opened++;
    if (number == missing)
      return ERROR_FILE_NOT_FOUND;
    if (number == refused)
      return ERROR_ACCESS_DENIED;
    rights |= wanted;
    // A real key, so that closing it works. This one is on every machine.
    const ::LSTATUS code = ::RegOpenKeyExW(
        root, L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters", options, wanted, out);
    keys[static_cast<std::size_t>(number)] = *out;
    return code;
  }
  static ::LSTATUS WINAPI notify(::HKEY key, ::BOOL all_below, ::DWORD of, ::HANDLE event,
                                 ::BOOL later) {
    waited = waited || later == FALSE;
    filter = of;
    below = all_below;
    if (++asked > fail_asking_from)
      return ERROR_KEY_DELETED;
    for (std::size_t i = 0; i < keys.size(); ++i)
      if (keys[i] == key)
        armed[i] = event;
    return ERROR_SUCCESS;
  }
};

} // namespace vtr::iphelper::testing
