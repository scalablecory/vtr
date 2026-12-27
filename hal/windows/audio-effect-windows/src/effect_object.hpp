// The object that Windows' audio engine makes and calls for an effect: an audio processing
// object of Windows 11 (decision 0254 items 4 to 13, and its table of the methods).
//
// Three kinds of threads call it. The audio thread calls `APOProcess` and the two `Calc`
// methods, and nothing there allocates, locks, waits or calls Windows. The engine's other
// threads, and the serial queue on which Windows tells of changed settings, take `lock_`,
// which the audio thread never touches. The engine does not lock or unlock the object while a
// block is processed.
//
// While `lock_` is held, no interface of the engine's is called: a store can take long, or call
// this object on the same thread. So the store is read without it, and of reads that overlap
// the one that began last counts. Whoever changes the store reads it after that, so that in the
// end the effect is what the store says.
#pragma once
#include "locked_pages.hpp"
#include "media_type.hpp"
#include "store.hpp"
#include "windows.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <optional>
#include <vector>

namespace vtr::audio_effect::windows {
// Lines for Windows' log, kept until `lock_` is given back.
class lines_to_log {
public:
  void add(APO_LOG_LEVEL level, const char* what, DWORD code = 0) noexcept {
    if (count_ < all_.size())
      all_[count_++] = {level, what, code};
  }
  void write(IAudioProcessingObjectLoggingService* to) const noexcept; // null: nowhere

private:
  struct line {
    APO_LOG_LEVEL level;
    const char* what; // a static text
    DWORD code;
  };
  std::array<line, 4> all_{};
  std::size_t count_ = 0;
};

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

  // Pages of its own, as the audio thread reads the object: they are locked with the format.
  static void* operator new(std::size_t bytes);
  static void operator delete(void* at) noexcept;

  // The IUnknown that is this object's own, whatever is around it.
  IUnknown* own() noexcept { return &inner_; }

  STDMETHODIMP QueryInterface(REFIID iid, void** out) noexcept override {
    return outer_->QueryInterface(iid, out);
  }
  STDMETHODIMP_(ULONG) AddRef() noexcept override { return outer_->AddRef(); }
  STDMETHODIMP_(ULONG) Release() noexcept override { return outer_->Release(); }

  // IAudioProcessingObject
  // The state that it leaves is the one that there is, with the tail of the sound before: it may
  // come while a block is processed, and must not wait or touch memory that is paged out. A new
  // lock makes a new chain.
  STDMETHODIMP Reset() noexcept override { return S_OK; }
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

  // What `Initialize` got from the engine. It is kept to the end, so that a pointer to it holds
  // for as long as a call of the object does. Each may be missing.
  struct engine_parts {
    reference<IMMDevice> device;
    reference<IAudioSystemEffectsPropertyStore> store;
    reference<IAudioProcessingObjectLoggingService> log;
  };
  // The same, for a call without `lock_`.
  struct engine_faces {
    IMMDevice* device = nullptr;
    IAudioSystemEffectsPropertyStore* store = nullptr;
    IAudioProcessingObjectLoggingService* log = nullptr;
  };

  ~effect_object();
  HRESULT find(REFIID iid, void** out) noexcept;
  HRESULT take_system(const APOInitSystemEffects3& from, engine_parts& to) const noexcept;
  // These two without `lock_`. `reload` reads the store and tells the audio thread; it returns
  // why it could not, or S_FALSE when there is no store.
  engine_faces faces() const noexcept;
  HRESULT reload() noexcept;
  // Tells a program that asks (`settings::room`) how much room the effect leaves now. Without
  // `lock_`; nothing plays, or the effect leaves no room by itself: no answer.
  void answer() noexcept;
  // Whether sound goes through the effect now; takes `lock_`.
  [[nodiscard]] bool is_heard() const noexcept;
  // `LockForProcess` with what it read of the engine's; takes `lock_`.
  HRESULT lock_format(const std::optional<wave_format>& from, const std::optional<wave_format>& to,
                      UINT32 most_in, UINT32 most_out, lines_to_log& lines) noexcept;
  // The rest with `lock_` held, except in the destructor. `turn_to` returns a line for the log
  // when not all of `to` can be heard, or null.
  const char* turn_to(settings_state&& to) noexcept;
  // Tells the audio thread. Returns why the effect cannot have this, or null.
  const char* tell(const host::standing& to) noexcept;
  void drop() noexcept; // what runs
  void signal_lists() const noexcept;
  [[nodiscard]] bool shown_on() const noexcept;
  [[nodiscard]] bool can_run() const noexcept { return !refused_; }

  inner inner_;
  IUnknown* outer_;
  std::atomic<ULONG> count_{1};
  const GUID id_;

  // The audio thread's while the format is locked: set before, by `LockForProcess`.
  void* room_ = nullptr;         // what runs, in `pages_`; null: the sound passes as it is
  UINT32 channels_ = 0;          // 0: no format is locked
  UINT32 most_frames_ = 0;       // of a block, as both sides agreed
  std::uint64_t late_ticks_ = 0; // the delay, in ticks of the performance counter

  // The rest is behind `lock_`.
  mutable lock lock_;
  enum class stage : std::uint8_t { fresh, starting, ready } stage_ = stage::fresh; // Initialize
  bool refused_ = false; // the locked format is one that the effect cannot take
  double rate_ = 0;
  locked_pages pages_;
  std::optional<locked_code> code_;
  settings_state now_;         // what is stored, as far as it was read
  std::vector<double> played_; // the knobs that what runs has: others than `now_`'s when it
                               // cannot have those
  // Each read of the store takes the next number before it begins.
  std::uint64_t reads_ = 0, newest_read_ = 0; // `newest_read_`: the one that `now_` is of
  engine_parts parts_;                        // set once, before `ready`
  event effects_changed_, states_changed_;
  // Where its answers go: this object's alone from its first lock to its end, so that no other
  // writes there while one of its calls still does. None left: it does not answer.
  std::optional<unsigned> answers_at_;
};
} // namespace vtr::audio_effect::windows
