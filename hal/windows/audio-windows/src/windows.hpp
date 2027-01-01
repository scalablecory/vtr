// WASAPI and endpoint notification interfaces. Include Windows headers after VTR headers:
// windows.h defines `small`, `near` and `far`.
#pragma once

#include <vtr/audio_output/windows.hpp>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <audioclient.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <objbase.h>
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace vtr::audio_output::windows::detail {

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnon-virtual-dtor"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wnon-virtual-dtor"
#endif

template <class Face>
class com_ref {
public:
  com_ref() = default;
  com_ref(const com_ref&) = delete;
  com_ref& operator=(const com_ref&) = delete;
  com_ref(com_ref&& from) noexcept : value_(std::exchange(from.value_, nullptr)) {}
  com_ref& operator=(com_ref&& from) noexcept {
    std::swap(value_, from.value_);
    return *this;
  }
  ~com_ref() {
    if (value_ != nullptr)
      value_->Release();
  }

  Face** out() noexcept { return &value_; }
  void** any() noexcept { return reinterpret_cast<void**>(&value_); }
  Face* operator->() const noexcept { return value_; }
  explicit operator bool() const noexcept { return value_ != nullptr; }
  void clear() noexcept {
    if (value_ != nullptr) {
      value_->Release();
      value_ = nullptr;
    }
  }

private:
  Face* value_ = nullptr;
};

[[nodiscard]] bool is_float32(const WAVEFORMATEX& format) noexcept;
[[nodiscard]] bool exact_mix_format(const WAVEFORMATEX& format,
                                    const audio_output::request& requested) noexcept;
[[nodiscard]] DWORD wait_milliseconds(vtr::time::duration timeout) noexcept;

// Device and endpoint change signals. The notification never allocates or touches the callback.
class endpoint_notifications final : public IMMNotificationClient {
public:
  endpoint_notifications(HANDLE wake, std::wstring id) noexcept;
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** object) noexcept override;
  ULONG STDMETHODCALLTYPE AddRef() noexcept override;
  ULONG STDMETHODCALLTYPE Release() noexcept override;
  HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR id, DWORD state) noexcept override;
  HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) noexcept override { return S_OK; }
  HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR id) noexcept override;
  HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role,
                                                   LPCWSTR id) noexcept override;
  HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) noexcept override {
    return S_OK;
  }
  [[nodiscard]] bool lost() const noexcept { return lost_.load(std::memory_order_acquire); }

private:
  void signal_loss() noexcept;
  std::atomic<ULONG> references_{1};
  HANDLE wake_;
  std::wstring id_;
  std::atomic<bool> lost_{false};
};

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

} // namespace vtr::audio_output::windows::detail
