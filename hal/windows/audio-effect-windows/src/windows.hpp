// Windows' interfaces for audio effects, and what the sources of this library share to use
// them. vtr's audio headers come first: windows.h defines `small`, `near` and `far`.
#pragma once
#include <vtr/audio_effect/host.hpp>
#include <vtr/audio_effect/wave_format.hpp>
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// Behind windows.h:
#include <audioenginebaseapo.h>
#include <audioengineextensionapo.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <objbase.h>
#include <propidl.h>
#include <propsys.h>
#include <servprov.h>
// Above, the order counts.
#include <array>
#include <atomic>
#include <cstdint>
#include <new>
#include <utility>

// COM's ways, for the sources that include this: `__uuidof` names an interface's id, and an
// interface has virtual functions without a virtual destructor, as an object deletes itself.
#pragma clang diagnostic ignored "-Wlanguage-extension-token"
#pragma clang diagnostic ignored "-Wnon-virtual-dtor"

namespace vtr::audio_effect::windows {
constexpr GUID guid_of(const std::array<std::uint8_t, 16>& id) noexcept {
  return {static_cast<unsigned long>(id[0]) << 24 | static_cast<unsigned long>(id[1]) << 16 |
              static_cast<unsigned long>(id[2]) << 8 | id[3],
          static_cast<unsigned short>(id[4] << 8 | id[5]),
          static_cast<unsigned short>(id[6] << 8 | id[7]),
          {id[8], id[9], id[10], id[11], id[12], id[13], id[14], id[15]}};
}
// SID_AudioProcessingObjectLoggingService, which the SDK only declares.
inline constexpr GUID logging_service{
    0x8b8008af, 0x09f9, 0x456e, {0xa1, 0x73, 0xbd, 0xb5, 0x84, 0x99, 0xbc, 0xe7}};

// A reference to a COM object, given back when it goes.
template <class Face>
class reference {
public:
  reference() = default;
  // Takes a reference of its own; `to` may be null.
  explicit reference(Face* to) noexcept : to_(to) {
    if (to_ != nullptr)
      to_->AddRef();
  }
  reference(reference&& from) noexcept : to_(std::exchange(from.to_, nullptr)) {}
  reference& operator=(reference&& from) noexcept {
    std::swap(to_, from.to_);
    return *this;
  }
  ~reference() {
    if (to_ != nullptr)
      to_->Release();
  }
  // Where a function puts the reference that it hands out; there is none yet.
  Face** out() noexcept { return &to_; }
  void** any() noexcept { return reinterpret_cast<void**>(&to_); }
  Face* get() const noexcept { return to_; }
  Face* operator->() const noexcept { return to_; }
  Face& operator*() const noexcept { return *to_; }
  explicit operator bool() const noexcept { return to_ != nullptr; }

private:
  Face* to_ = nullptr;
};

// How many objects of this DLL somebody may still hold, and locks of its class factory: while
// there is one, the DLL stays (DllCanUnloadNow). An object counts from before anybody has it
// until its memory is given back, so it does that in its `operator new` and `operator delete`.
inline constinit std::atomic<long> alive{0};

// The two for an object on the heap.
struct counts_as_alive {
  static void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept {
    void* const made = ::operator new(bytes, std::nothrow);
    alive += made != nullptr;
    return made;
  }
  static void operator delete(void* at) noexcept {
    ::operator delete(at);
    --alive;
  }
  static void operator delete(void* at, const std::nothrow_t&) noexcept { operator delete(at); }
};

// A lock without a constructor to run or memory to take: writers of the settings.
class lock {
public:
  void take() noexcept { AcquireSRWLockExclusive(&lock_); }
  void give() noexcept { ReleaseSRWLockExclusive(&lock_); }

private:
  SRWLOCK lock_ = SRWLOCK_INIT;
};
class holding {
public:
  explicit holding(lock& of) noexcept : of_(of) { of_.take(); }
  ~holding() { of_.give(); }
  holding(const holding&) = delete;

private:
  lock& of_;
};

// COM's boundary: what `call` throws becomes a result (decision 0254 item 5).
template <class Call>
HRESULT guarded(const Call& call) noexcept {
  try {
    return call();
  } catch (const std::bad_alloc&) {
    return E_OUTOFMEMORY;
  } catch (...) {
    return E_FAIL;
  }
}
} // namespace vtr::audio_effect::windows
