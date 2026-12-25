// The methods of the effect's object; contracts in effect_object.hpp and, for each method, in
// Microsoft's reference and the table of decision 0254.
#include "effect_object.hpp"

#include <algorithm>
#include <cstring>
#include <span>

namespace vtr::audio_effect::windows {
constinit std::atomic<long> alive{0};
using detail::the_effect;

namespace {
void copy_text(WCHAR (&to)[256], const char* from) noexcept {
  if (MultiByteToWideChar(CP_UTF8, 0, from, -1, to, 256) == 0)
    to[255] = 0; // it was too long, and is cut off
}
bool same_sound(const wave_format& a, const wave_format& b) noexcept {
  return a.rate == b.rate && a.channels == b.channels;
}
} // namespace

effect_object::effect_object(IUnknown* outer)
    : inner_(*this), outer_(outer != nullptr ? outer : &inner_), id_(guid_of(the_effect.id)),
      now_(the_effect.dials) {
  ++alive;
}
effect_object::~effect_object() {
  drop();
  --alive;
}

HRESULT effect_object::find(REFIID iid, void** out) noexcept {
  if (out == nullptr)
    return E_POINTER;
  IUnknown* face = nullptr;
  if (iid == __uuidof(IUnknown)) {
    face = &inner_;
  } else if (iid == __uuidof(IAudioProcessingObject)) {
    face = static_cast<IAudioProcessingObject*>(this);
  } else if (iid == __uuidof(IAudioProcessingObjectRT)) {
    face = static_cast<IAudioProcessingObjectRT*>(this);
  } else if (iid == __uuidof(IAudioProcessingObjectConfiguration)) {
    face = static_cast<IAudioProcessingObjectConfiguration*>(this);
  } else if (iid == __uuidof(IAudioSystemEffects) || iid == __uuidof(IAudioSystemEffects2) ||
             iid == __uuidof(IAudioSystemEffects3)) {
    face = static_cast<IAudioSystemEffects3*>(this);
  } else if (iid == __uuidof(IAudioProcessingObjectNotifications)) {
    face = static_cast<IAudioProcessingObjectNotifications*>(this);
  }
  *out = face;
  if (face == nullptr)
    return E_NOINTERFACE;
  face->AddRef();
  return S_OK;
}

void effect_object::log(APO_LOG_LEVEL level, const char* what, DWORD code) const noexcept {
  if (log_)
    log_->ApoLog(level, L"%hs: %hs (0x%08lx)", the_effect.about.name, what, code);
}

HRESULT effect_object::GetLatency(HNSTIME* time) noexcept {
  if (time == nullptr)
    return E_POINTER;
  const holding held(lock_);
  *time =
      room_ != nullptr
          ? static_cast<HNSTIME>(static_cast<double>(the_effect.delay(room_)) * 1e7 / rate_ + 0.5)
          : 0;
  return S_OK;
}

HRESULT effect_object::GetRegistrationProperties(APO_REG_PROPERTIES** out) noexcept {
  if (out == nullptr)
    return E_POINTER;
  *out = static_cast<APO_REG_PROPERTIES*>(CoTaskMemAlloc(sizeof(APO_REG_PROPERTIES)));
  if (*out == nullptr)
    return E_OUTOFMEMORY;
  APO_REG_PROPERTIES& is = **out;
  is = {};
  is.clsid = id_;
  is.Flags = static_cast<APO_FLAG>(APO_FLAG_DEFAULT | APO_FLAG_INPLACE);
  copy_text(is.szFriendlyName, the_effect.about.name);
  copy_text(is.szCopyrightInfo, the_effect.about.maker);
  is.u32MajorVersion = the_effect.major;
  is.u32MinorVersion = the_effect.minor;
  is.u32MinInputConnections = is.u32MaxInputConnections = 1;
  is.u32MinOutputConnections = is.u32MaxOutputConnections = 1;
  is.u32MaxInstances = MAXUINT32;
  is.u32NumAPOInterfaces = 1;
  is.iidAPOInterfaceList[0] = __uuidof(IAudioProcessingObject);
  return S_OK;
}

HRESULT effect_object::Initialize(UINT32 size, BYTE* data) noexcept {
  if ((data == nullptr) != (size == 0))
    return E_INVALIDARG;
  APOInitBaseStruct base{};
  if (data != nullptr) {
    if (size < sizeof base)
      return E_INVALIDARG;
    std::memcpy(&base, data, sizeof base);
    if (base.cbSize != size)
      return E_INVALIDARG;
    if (base.clsid != id_)
      return APOERR_INVALID_APO_CLSID;
  }
  {
    const holding held(lock_);
    if (initialized_)
      return APOERR_ALREADY_INITIALIZED;
    initialized_ = true;
    // The structures of older Windows have other sizes, and no store: the effect then plays
    // as it is at first.
    if (size == sizeof(APOInitSystemEffects3)) {
      APOInitSystemEffects3 system;
      std::memcpy(&system, data, sizeof system);
      if (const HRESULT got = take_system(system); FAILED(got))
        log(APO_LOG_LEVEL_WARNING, "this output has no stored settings", static_cast<DWORD>(got));
    }
  }
  reload();
  return S_OK;
}

// Keeps what a later call needs of the engine: the log, the output, and its store.
HRESULT effect_object::take_system(const APOInitSystemEffects3& from) noexcept {
  if (from.pServiceProvider != nullptr)
    (void)from.pServiceProvider->QueryService(
        logging_service, __uuidof(IAudioProcessingObjectLoggingService), log_.any());
  if (from.pDeviceCollection == nullptr)
    return E_POINTER;
  if (const HRESULT got =
          from.pDeviceCollection->Item(from.nSoftwareIoDeviceInCollection, device_.out());
      FAILED(got))
    return got;
  PROPVARIANT whose;
  PropVariantInit(&whose);
  whose.vt = VT_CLSID;
  GUID id = id_;
  whose.puuid = &id; // ours: it is not to be cleared
  return device_->Activate(__uuidof(IAudioSystemEffectsPropertyStore), CLSCTX_INPROC_SERVER, &whose,
                           store_.any());
}

HRESULT effect_object::IsInputFormatSupported(IAudioMediaType* other, IAudioMediaType* asked,
                                              IAudioMediaType** out) noexcept {
  if (asked == nullptr || out == nullptr)
    return E_POINTER;
  *out = nullptr;
  const auto is = read_media_type(asked);
  if (!is)
    return APOERR_FORMAT_NOT_SUPPORTED;
  if (other != nullptr) {
    const auto side = read_media_type(other);
    if (!side || !side->float32 || !same_sound(*side, *is))
      return APOERR_FORMAT_NOT_SUPPORTED;
  }
  if (is->float32) {
    asked->AddRef();
    *out = asked;
    return S_OK;
  }
  *out = new (std::nothrow) float_media_type(*is);
  return *out != nullptr ? S_FALSE : E_OUTOFMEMORY;
}

HRESULT effect_object::GetInputChannelCount(UINT32* count) noexcept {
  if (count == nullptr)
    return E_POINTER;
  const holding held(lock_);
  *count = channels_;
  return channels_ != 0 ? S_OK : APOERR_NOT_INITIALIZED;
}

HRESULT effect_object::LockForProcess(UINT32 ins, APO_CONNECTION_DESCRIPTOR** in, UINT32 outs,
                                      APO_CONNECTION_DESCRIPTOR** out) noexcept {
  if (in == nullptr || out == nullptr)
    return E_POINTER;
  if (ins != 1 || outs != 1)
    return APOERR_NUM_CONNECTIONS_INVALID;
  if (in[0] == nullptr || out[0] == nullptr)
    return E_POINTER;
  const holding held(lock_);
  if (!initialized_)
    return APOERR_NOT_INITIALIZED;
  if (channels_ != 0)
    return APOERR_APO_LOCKED;
  const auto from = read_media_type(in[0]->pFormat), to = read_media_type(out[0]->pFormat);
  if (!from || !to || !from->float32 || !to->float32 || !same_sound(*from, *to))
    return APOERR_INVALID_CONNECTION_FORMAT;
  if (out[0]->u32MaxFrameCount < in[0]->u32MaxFrameCount)
    return APOERR_INVALID_OUTPUT_MAXFRAMECOUNT;

  locked_pages pages(the_effect.bytes);
  if (pages.at() == nullptr)
    return E_OUTOFMEMORY;
  const HRESULT made = guarded([&] {
    the_effect.make(pages.at(), from->form(), now_.standing());
    return S_OK;
  });
  if (made == E_OUTOFMEMORY)
    return made;
  rate_ = from->rate;
  channels_ = from->channels;
  if (FAILED(made)) {
    log(APO_LOG_LEVEL_ERROR, "the effect threw: sound passes unchanged");
    refused_ = true;
    signal_lists();
    return S_OK;
  }
  code_.emplace();
  if (pages.lock_error() != 0)
    log(APO_LOG_LEVEL_WARNING, "its memory may be paged out", pages.lock_error());
  if (locked_code::lock_error() != 0)
    log(APO_LOG_LEVEL_WARNING, "its code may be paged out", locked_code::lock_error());
  pages_ = std::move(pages);
  if (const audio::refusal* why = the_effect.refused(pages_.at()); why != nullptr) {
    log(APO_LOG_LEVEL_WARNING, describe(*why));
    refused_ = true;
  }
  LARGE_INTEGER ticks{}; // a second
  QueryPerformanceFrequency(&ticks);
  late_ticks_ = static_cast<std::uint64_t>(static_cast<double>(the_effect.delay(pages_.at())) *
                                           static_cast<double>(ticks.QuadPart) / rate_);
  room_ = pages_.at();
  if (refused_)
    signal_lists();
  return S_OK;
}

HRESULT effect_object::UnlockForProcess() noexcept {
  const holding held(lock_);
  if (channels_ == 0)
    return APOERR_ALREADY_UNLOCKED;
  drop();
  return S_OK;
}
void effect_object::drop() noexcept {
  if (room_ != nullptr)
    the_effect.end(room_);
  room_ = nullptr;
  channels_ = 0;
  late_ticks_ = 0;
  pages_ = {};
  code_.reset();
  if (std::exchange(refused_, false))
    signal_lists();
}

void effect_object::APOProcess(UINT32 ins, APO_CONNECTION_PROPERTY** in, UINT32 outs,
                               APO_CONNECTION_PROPERTY** out) noexcept {
  if (ins != 1 || outs != 1 || channels_ == 0)
    return;
  const APO_CONNECTION_PROPERTY& from = *in[0];
  APO_CONNECTION_PROPERTY& to = *out[0];
  to.u32ValidFrameCount = from.u32ValidFrameCount;
  if (from.u32Signature == APO_CONNECTION_PROPERTY_V2_SIGNATURE &&
      to.u32Signature == APO_CONNECTION_PROPERTY_V2_SIGNATURE)
    // When the first frame was to play: what comes out went in earlier by the delay.
    reinterpret_cast<APO_CONNECTION_PROPERTY_V2&>(to).u64QPCTime =
        reinterpret_cast<const APO_CONNECTION_PROPERTY_V2&>(from).u64QPCTime - late_ticks_;
  if (from.u32BufferFlags == BUFFER_INVALID) {
    to.u32BufferFlags = BUFFER_INVALID; // there is no sound to read
    return;
  }
  bool silent = from.u32BufferFlags == BUFFER_SILENT;
  const std::span<float> sound(reinterpret_cast<float*>(to.pBuffer),
                               std::size_t{from.u32ValidFrameCount} * channels_);
  if (!silent && from.pBuffer != to.pBuffer)
    std::memcpy(sound.data(), reinterpret_cast<const void*>(from.pBuffer), sound.size_bytes());
  if (room_ != nullptr)
    silent = the_effect.process(room_, sound, silent);
  else if (silent)
    std::ranges::fill(sound, 0.0F);
  to.u32BufferFlags = silent ? BUFFER_SILENT : BUFFER_VALID;
}

HRESULT effect_object::event::keep(HANDLE theirs) noexcept {
  if (theirs == nullptr)
    return S_OK;
  HANDLE ours = nullptr;
  if (DuplicateHandle(GetCurrentProcess(), theirs, GetCurrentProcess(), &ours, EVENT_MODIFY_STATE,
                      FALSE, 0) == 0)
    return HRESULT_FROM_WIN32(GetLastError());
  if (HANDLE before = std::exchange(handle_, ours); before != nullptr)
    CloseHandle(before);
  return S_OK;
}
effect_object::event::~event() {
  if (handle_ != nullptr)
    CloseHandle(handle_);
}
void effect_object::event::signal() const noexcept {
  if (handle_ != nullptr)
    SetEvent(handle_);
}
void effect_object::signal_lists() const noexcept {
  effects_changed_.signal();
  states_changed_.signal();
}
bool effect_object::shown_on() const noexcept { return now_.on && can_run(); }

HRESULT effect_object::GetEffectsList(GUID** out, UINT* count, HANDLE changed) noexcept {
  if (out == nullptr || count == nullptr)
    return E_POINTER;
  *out = nullptr;
  *count = 0;
  const holding held(lock_);
  if (shown_on()) {
    *out = static_cast<GUID*>(CoTaskMemAlloc(sizeof(GUID)));
    if (*out == nullptr)
      return E_OUTOFMEMORY;
    **out = id_;
    *count = 1;
  }
  const HRESULT kept = effects_changed_.keep(changed);
  if (FAILED(kept)) {
    CoTaskMemFree(std::exchange(*out, nullptr));
    *count = 0;
  }
  return kept;
}

HRESULT effect_object::GetControllableSystemEffectsList(AUDIO_SYSTEMEFFECT** out, UINT* count,
                                                        HANDLE changed) noexcept {
  if (out == nullptr || count == nullptr)
    return E_POINTER;
  *count = 0;
  *out = static_cast<AUDIO_SYSTEMEFFECT*>(CoTaskMemAlloc(sizeof(AUDIO_SYSTEMEFFECT)));
  if (*out == nullptr)
    return E_OUTOFMEMORY;
  const holding held(lock_);
  if (const HRESULT kept = states_changed_.keep(changed); FAILED(kept)) {
    CoTaskMemFree(std::exchange(*out, nullptr));
    return kept;
  }
  **out = {.id = id_,
           .canSetState = can_run() ? TRUE : FALSE,
           .state = shown_on() ? AUDIO_SYSTEMEFFECT_STATE_ON : AUDIO_SYSTEMEFFECT_STATE_OFF};
  *count = 1;
  return S_OK;
}

HRESULT effect_object::SetAudioSystemEffectState(GUID id, AUDIO_SYSTEMEFFECT_STATE state) noexcept {
  if (id != id_)
    return E_INVALIDARG;
  const bool on = state == AUDIO_SYSTEMEFFECT_STATE_ON;
  IAudioSystemEffectsPropertyStore* store = nullptr;
  {
    const holding held(lock_);
    store = store_.get(); // set once, by `Initialize`, and kept until the end
  }
  // The store first, and without the lock: Windows may tell of the change at once.
  if (store != nullptr) {
    const change one{.key = on_key, .value = on ? 1.0 : 0.0, .is_switch = true};
    if (const HRESULT wrote = write_settings(*store, id_, {&one, 1}); FAILED(wrote))
      return wrote;
  }
  return guarded([&] {
    const holding held(lock_);
    if (now_.on == on)
      return S_OK;
    settings_state to = now_;
    to.on = on;
    turn_to(std::move(to));
    return S_OK;
  });
}

const char* effect_object::tell(const settings_state& to) {
  if (room_ == nullptr || refused_)
    return nullptr; // the next lock begins with it
  try {
    const auto why = the_effect.turn(room_, to.standing());
    return why ? describe(*why) : nullptr;
  } catch (const std::bad_alloc&) {
    throw;
  } catch (...) {
    return "the effect threw";
  }
}

void effect_object::turn_to(settings_state&& to) {
  if (const char* why = tell(to); why != nullptr) {
    log(APO_LOG_LEVEL_WARNING, why);
    // The knobs stay, and what is beside them still counts: above all, off.
    to.knobs = now_.knobs;
    if (tell(to) != nullptr)
      return;
  }
  const bool shown = shown_on();
  now_ = std::move(to);
  if (shown != shown_on())
    signal_lists();
}

void effect_object::reload() noexcept {
  const holding held(lock_);
  if (!store_)
    return;
  const HRESULT read = guarded([&] {
    settings_state to(the_effect.dials);
    const HRESULT got = read_settings(*store_, id_, the_effect.dials, to);
    if (SUCCEEDED(got))
      turn_to(std::move(to));
    return got;
  });
  if (FAILED(read))
    log(APO_LOG_LEVEL_WARNING, "the stored settings cannot be used", static_cast<DWORD>(read));
}

HRESULT effect_object::GetApoNotificationRegistrationInfo(APO_NOTIFICATION_DESCRIPTOR** out,
                                                          DWORD* count) noexcept {
  if (out == nullptr || count == nullptr)
    return E_POINTER;
  *out = nullptr;
  *count = 0;
  const holding held(lock_);
  if (!store_)
    return S_OK; // nothing can change
  auto* const one = static_cast<APO_NOTIFICATION_DESCRIPTOR*>(
      CoTaskMemAlloc(sizeof(APO_NOTIFICATION_DESCRIPTOR)));
  if (one == nullptr)
    return E_OUTOFMEMORY;
  *one = {};
  one->type = APO_NOTIFICATION_TYPE_SYSTEM_EFFECTS_PROPERTY_CHANGE;
  one->audioSystemEffectsPropertyChange = {.device = device_.get(), .propertyStoreContext = id_};
  device_->AddRef(); // the caller's
  *out = one;
  *count = 1;
  return S_OK;
}

void effect_object::HandleNotification(APO_NOTIFICATION* what) noexcept {
  if (what != nullptr && what->type == APO_NOTIFICATION_TYPE_SYSTEM_EFFECTS_PROPERTY_CHANGE &&
      what->audioSystemEffectsPropertyChange.propertyStoreContext == id_)
    reload();
}
} // namespace vtr::audio_effect::windows
