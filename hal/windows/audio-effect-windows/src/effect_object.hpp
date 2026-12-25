// The object that Windows' audio engine makes and calls for an effect: an audio processing
// object of Windows 11 (decision 0254 items 4 to 13, and its table of the methods).
//
// Three kinds of threads call it. The audio thread calls `APOProcess` and the two `Calc`
// methods, and nothing there allocates, locks, waits or calls Windows. The engine's other
// threads, and the serial queue on which Windows tells of changed settings, take `lock_`,
// which the audio thread never touches. The engine does not lock or unlock the object while a
// block is processed.
#pragma once
#include "locked_pages.hpp"
#include "media_type.hpp"
#include "store.hpp"
#include "windows.hpp"

#include <atomic>
#include <cstddef>
#include <optional>

namespace vtr::audio_effect::windows {
// How many objects and locks of the class factory there are, for DllCanUnloadNow.
extern constinit std::atomic<long> alive;

class effect_object final : public IAudioProcessingObject,
                            public IAudioProcessingObjectRT,
                            public IAudioProcessingObjectConfiguration,
                            public IAudioSystemEffects3,
                            public IAudioProcessingObjectNotifications {
public:
  // `outer` is the engine's object around this one, which then counts and answers for it, or
  // null. Throws: `std::bad_alloc`. It begins with one reference, on `own()`.
  explicit effect_object(IUnknown* outer);
  effect_object(const effect_object&) = delete;

  // The IUnknown that is this object's own, whatever is around it.
  IUnknown* own() noexcept { return &inner_; }

  STDMETHODIMP QueryInterface(REFIID iid, void** out) noexcept override {
    return outer_->QueryInterface(iid, out);
  }
  STDMETHODIMP_(ULONG) AddRef() noexcept override { return outer_->AddRef(); }
  STDMETHODIMP_(ULONG) Release() noexcept override { return outer_->Release(); }

  // IAudioProcessingObject
  STDMETHODIMP Reset() noexcept override { return S_OK; } // a new lock makes a new chain
  STDMETHODIMP GetLatency(HNSTIME* time) noexcept override;
  STDMETHODIMP GetRegistrationProperties(APO_REG_PROPERTIES** out) noexcept override;
  STDMETHODIMP Initialize(UINT32 size, BYTE* data) noexcept override;
  STDMETHODIMP IsInputFormatSupported(IAudioMediaType* other, IAudioMediaType* asked,
                                      IAudioMediaType** out) noexcept override;
  STDMETHODIMP IsOutputFormatSupported(IAudioMediaType* other, IAudioMediaType* asked,
                                       IAudioMediaType** out) noexcept override {
    return IsInputFormatSupported(other, asked, out);
  }
  STDMETHODIMP GetInputChannelCount(UINT32* count) noexcept override;

  // IAudioProcessingObjectConfiguration
  STDMETHODIMP LockForProcess(UINT32 ins, APO_CONNECTION_DESCRIPTOR** in, UINT32 outs,
                              APO_CONNECTION_DESCRIPTOR** out) noexcept override;
  STDMETHODIMP UnlockForProcess() noexcept override;

  // IAudioProcessingObjectRT: the audio thread
  STDMETHODIMP_(void)
  APOProcess(UINT32 ins, APO_CONNECTION_PROPERTY** in, UINT32 outs,
             APO_CONNECTION_PROPERTY** out) noexcept override;
  STDMETHODIMP_(UINT32) CalcInputFrames(UINT32 frames) noexcept override { return frames; }
  STDMETHODIMP_(UINT32) CalcOutputFrames(UINT32 frames) noexcept override { return frames; }

  // IAudioSystemEffects2 and 3: what Windows shows, and its switch
  STDMETHODIMP GetEffectsList(GUID** out, UINT* count, HANDLE changed) noexcept override;
  STDMETHODIMP GetControllableSystemEffectsList(AUDIO_SYSTEMEFFECT** out, UINT* count,
                                                HANDLE changed) noexcept override;
  STDMETHODIMP SetAudioSystemEffectState(GUID id, AUDIO_SYSTEMEFFECT_STATE state) noexcept override;

  // IAudioProcessingObjectNotifications
  STDMETHODIMP GetApoNotificationRegistrationInfo(APO_NOTIFICATION_DESCRIPTOR** out,
                                                  DWORD* count) noexcept override;
  STDMETHODIMP_(void) HandleNotification(APO_NOTIFICATION* what) noexcept override;

private:
  // The object's own IUnknown, which no other object can take over.
  struct inner final : IUnknown {
    effect_object& of;
    explicit inner(effect_object& object) noexcept : of(object) {}
    STDMETHODIMP QueryInterface(REFIID iid, void** out) noexcept override {
      return of.find(iid, out);
    }
    STDMETHODIMP_(ULONG) AddRef() noexcept override { return ++of.count_; }
    STDMETHODIMP_(ULONG) Release() noexcept override {
      const ULONG left = --of.count_;
      if (left == 0)
        delete &of;
      return left;
    }
  };
  // An event of the engine, by a handle of our own.
  class event {
  public:
    event() = default;
    HRESULT keep(HANDLE theirs) noexcept; // null: the one before stays
    void signal() const noexcept;
    ~event();
    event(const event&) = delete;

  private:
    HANDLE handle_ = nullptr;
  };

  ~effect_object();
  HRESULT find(REFIID iid, void** out) noexcept;
  HRESULT take_system(const APOInitSystemEffects3& from) noexcept;
  void reload() noexcept;            // reads the store and tells the audio thread
  void turn_to(settings_state&& to); // with `lock_` held; may throw, then unchanged
  // Tells the audio thread, with `lock_` held. Returns why the effect cannot have this, or null.
  const char* tell(const settings_state& to);
  void drop() noexcept;                         // with `lock_` held: what runs
  void signal_lists() const noexcept;           // with `lock_` held
  [[nodiscard]] bool shown_on() const noexcept; // with `lock_` held
  [[nodiscard]] bool can_run() const noexcept { return !refused_; }
  void log(APO_LOG_LEVEL level, const char* what, DWORD code = 0) const noexcept;

  inner inner_;
  IUnknown* outer_;
  std::atomic<ULONG> count_{1};
  const GUID id_;

  // The audio thread's while the format is locked: set before, by `LockForProcess`.
  void* room_ = nullptr;         // what runs, in `pages_`; null: the sound passes as it is
  UINT32 channels_ = 0;          // 0: no format is locked
  std::uint64_t late_ticks_ = 0; // the delay, in ticks of the performance counter

  // The rest is behind `lock_`.
  mutable lock lock_;
  bool initialized_ = false;
  bool refused_ = false; // the locked format is one that the effect cannot take
  double rate_ = 0;
  locked_pages pages_;
  std::optional<locked_code> code_;
  settings_state now_;
  reference<IMMDevice> device_;
  reference<IAudioSystemEffectsPropertyStore> store_;
  reference<IAudioProcessingObjectLoggingService> log_;
  event effects_changed_, states_changed_;
};
} // namespace vtr::audio_effect::windows
