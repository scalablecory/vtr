// The methods of the effect's object; contracts in effect_object.hpp and, for each method, in
// Microsoft's reference and the table of decision 0254.
#include "effect_object.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <span>

namespace vtr::audio_effect::windows {
using host::the_effect;

namespace {
void copy_text(WCHAR (&to)[256], const char* from) noexcept {
  if (MultiByteToWideChar(CP_UTF8, 0, from, -1, to, 256) == 0)
    to[255] = 0; // it was too long, and is cut off
}
bool same_sound(const wave_format& a, const wave_format& b) noexcept {
  return a.rate == b.rate && a.channels == b.channels;
}
// The places for answers that objects of this DLL have, a bit each.
constinit std::atomic<unsigned> places_taken{0};
std::optional<unsigned> take_place() noexcept {
  for (unsigned place = 0; place < most_answers; ++place)
    if ((places_taken.fetch_or(1U << place) & 1U << place) == 0)
      return place;
  return std::nullopt;
}
} // namespace

effect_object::effect_object(IUnknown* outer)
    : inner_(*this), outer_(outer != nullptr ? outer : &inner_), id_(guid_of(the_effect.id)),
      now_(the_effect.dials), played_(now_.knobs) {}
effect_object::~effect_object() {
  drop();
  if (answers_at_)
    places_taken.fetch_and(~(1U << *answers_at_));
}

void* effect_object::operator new(std::size_t bytes) {
  void* const at = VirtualAlloc(nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  if (at == nullptr)
    throw std::bad_alloc(); // NOLINT: what the standard library throws for it
  ++alive;
  return at;
}
void effect_object::operator delete(void* at) noexcept {
  VirtualFree(at, 0, MEM_RELEASE);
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

void lines_to_log::write(IAudioProcessingObjectLoggingService* to) const noexcept {
  for (std::size_t i = 0; to != nullptr && i < count_; ++i)
    to->ApoLog(all_[i].level, L"%hs: %hs (0x%08lx)", the_effect.about.name, all_[i].what,
               all_[i].code);
}

effect_object::engine_faces effect_object::faces() const noexcept {
  const holding held(lock_);
  if (stage_ != stage::ready)
    return {};
  return {.device = parts_.device.get(), .store = parts_.store.get(), .log = parts_.log.get()};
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
    if (stage_ != stage::fresh)
      return APOERR_ALREADY_INITIALIZED;
    stage_ = stage::starting;
  }
  engine_parts parts;
  // The structures of older Windows have other sizes, and no store: the effect then plays as it
  // is at first.
  if (size == sizeof(APOInitSystemEffects3)) {
    APOInitSystemEffects3 system;
    std::memcpy(&system, data, sizeof system);
    if (const HRESULT got = take_system(system, parts); FAILED(got)) {
      lines_to_log lines;
      lines.add(APO_LOG_LEVEL_WARNING, "this output has no stored settings",
                static_cast<DWORD>(got));
      lines.write(parts.log.get());
    }
  }
  {
    const holding held(lock_);
    parts_ = std::move(parts);
    stage_ = stage::ready;
  }
  (void)reload();
  return S_OK;
}

// Gets what a later call needs of the engine: the log, the output, and its store.
HRESULT effect_object::take_system(const APOInitSystemEffects3& from,
                                   engine_parts& to) const noexcept {
  if (from.pServiceProvider != nullptr)
    (void)from.pServiceProvider->QueryService(
        logging_service, __uuidof(IAudioProcessingObjectLoggingService), to.log.any());
  if (from.pDeviceCollection == nullptr)
    return E_POINTER;
  // The last device is the output. `nSoftwareIoDeviceInCollection` names one before it, a part
  // of the card, which has no store.
  UINT count = 0;
  if (const HRESULT got = from.pDeviceCollection->GetCount(&count); FAILED(got))
    return got;
  if (count == 0)
    return E_INVALIDARG;
  if (const HRESULT got = from.pDeviceCollection->Item(count - 1, to.device.out()); FAILED(got))
    return got;
  PROPVARIANT whose;
  PropVariantInit(&whose);
  whose.vt = VT_CLSID;
  GUID id = id_;
  whose.puuid = &id; // ours: it is not to be cleared
  return to.device->Activate(__uuidof(IAudioSystemEffectsPropertyStore), CLSCTX_INPROC_SERVER,
                             &whose, to.store.any());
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
    // Floats beside a side that is none are refused: they are already what would be offered.
    if (!side || !same_sound(*side, *is) || (is->float32 && !side->float32))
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
  const auto from = read_media_type(in[0]->pFormat), to = read_media_type(out[0]->pFormat);
  // What was stored before the format is locked plays from the first sample, also when nobody
  // told of it.
  (void)reload();
  lines_to_log lines;
  const HRESULT got =
      lock_format(from, to, in[0]->u32MaxFrameCount, out[0]->u32MaxFrameCount, lines);
  const engine_faces theirs = faces();
  if (SUCCEEDED(got) && theirs.store != nullptr && is_heard())
    // Only the program that installs asks for it: without it, the sound is the same.
    if (const HRESULT marked = write_mark(*theirs.store, id_); FAILED(marked))
      lines.add(APO_LOG_LEVEL_WARNING, "it cannot leave its mark", static_cast<DWORD>(marked));
  lines.write(theirs.log);
  return got;
}

HRESULT effect_object::lock_format(const std::optional<wave_format>& from,
                                   const std::optional<wave_format>& to, UINT32 most_in,
                                   UINT32 most_out, lines_to_log& lines) noexcept {
  const holding held(lock_);
  if (stage_ != stage::ready)
    return APOERR_NOT_INITIALIZED;
  if (channels_ != 0)
    return APOERR_APO_LOCKED;
  if (!from || !to || !from->float32 || !to->float32 || !same_sound(*from, *to))
    return APOERR_INVALID_CONNECTION_FORMAT;
  if (most_out < most_in)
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
  most_frames_ = most_in;
  code_.emplace();
  const DWORD mine = lock_pages(this, sizeof *this);
  if (const DWORD why = mine != 0 ? mine : pages.lock_error(); why != 0)
    lines.add(APO_LOG_LEVEL_WARNING, "its memory may be paged out", why);
  if (locked_code::lock_error() != 0)
    lines.add(APO_LOG_LEVEL_WARNING, "its code may be paged out", locked_code::lock_error());
  if (FAILED(made)) {
    lines.add(APO_LOG_LEVEL_ERROR, "the effect threw: sound passes unchanged");
    refused_ = true;
    signal_lists();
    return S_OK;
  }
  pages_ = std::move(pages);
  std::ranges::copy(now_.knobs, played_.begin());
  if (const audio::refusal* why = the_effect.refused(pages_.at()); why != nullptr) {
    lines.add(APO_LOG_LEVEL_WARNING, describe(*why));
    refused_ = true;
  }
  LARGE_INTEGER ticks{}; // a second
  QueryPerformanceFrequency(&ticks);
  late_ticks_ = static_cast<std::uint64_t>(static_cast<double>(the_effect.delay(pages_.at())) *
                                           static_cast<double>(ticks.QuadPart) / rate_);
  room_ = pages_.at();
  if (!answers_at_ && the_effect.now(room_))
    answers_at_ = take_place();
  if (refused_)
    signal_lists();
  return S_OK;
}

HRESULT effect_object::UnlockForProcess() noexcept {
  std::optional<double> learned; // that the store does not have yet
  {
    const holding held(lock_);
    if (channels_ == 0)
      return APOERR_ALREADY_UNLOCKED;
    if (room_ != nullptr)
      if (const auto now = the_effect.now(room_); now && now->needed)
        if (!now_.needed || std::fabs(now->needed->value - now_.needed->value) >= 0.05)
          learned = now->needed->value;
    drop();
  }
  const engine_faces theirs = faces();
  if (learned && theirs.store != nullptr) {
    const change one{.key = needed_key, .value = *learned, .is_switch = false};
    if (const HRESULT kept = write_settings(*theirs.store, id_, {&one, 1}); FAILED(kept)) {
      lines_to_log lines;
      lines.add(APO_LOG_LEVEL_WARNING, "it cannot keep how much room was needed",
                static_cast<DWORD>(kept));
      lines.write(theirs.log);
    }
  }
  return S_OK;
}
void effect_object::drop() noexcept {
  if (room_ != nullptr)
    the_effect.end(room_);
  room_ = nullptr;
  if (std::exchange(channels_, 0) != 0)
    VirtualUnlock(this, sizeof *this);
  most_frames_ = 0;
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
  // Neither buffer is longer than what was agreed, whatever the engine says now.
  const UINT32 frames = std::min(from.u32ValidFrameCount, most_frames_);
  to.u32ValidFrameCount = frames;
  if (from.u32Signature == APO_CONNECTION_PROPERTY_V2_SIGNATURE &&
      to.u32Signature == APO_CONNECTION_PROPERTY_V2_SIGNATURE) {
    // When the first frame was to play: what comes out went in earlier by the delay.
    const UINT64 when = reinterpret_cast<const APO_CONNECTION_PROPERTY_V2&>(from).u64QPCTime;
    reinterpret_cast<APO_CONNECTION_PROPERTY_V2&>(to).u64QPCTime =
        when - std::min(when, late_ticks_);
  }
  if (from.u32BufferFlags == BUFFER_INVALID) {
    to.u32BufferFlags = BUFFER_INVALID; // there is no sound to read
    return;
  }
  bool silent = from.u32BufferFlags == BUFFER_SILENT;
  const std::span<float> sound(reinterpret_cast<float*>(to.pBuffer),
                               std::size_t{frames} * channels_);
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
bool effect_object::is_heard() const noexcept {
  const holding held(lock_);
  return room_ != nullptr && can_run();
}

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
  if (id != id_ || (state != AUDIO_SYSTEMEFFECT_STATE_ON && state != AUDIO_SYSTEMEFFECT_STATE_OFF))
    return E_INVALIDARG;
  const bool on = state == AUDIO_SYSTEMEFFECT_STATE_ON;
  {
    const holding held(lock_);
    if (!can_run()) // as `canSetState` says
      return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
  }
  if (IAudioSystemEffectsPropertyStore* const store = faces().store; store != nullptr) {
    const change one{.key = on_key, .value = on ? 1.0 : 0.0, .is_switch = true};
    if (const HRESULT wrote = write_settings(*store, id_, {&one, 1}); FAILED(wrote))
      return wrote;
    // Not simply `on`: a program may have stored another value since.
    if (SUCCEEDED(reload()))
      return S_OK;
  }
  lines_to_log lines;
  const HRESULT got = guarded([&] {
    const holding held(lock_);
    settings_state to = now_;
    to.on = on;
    newest_read_ = ++reads_;
    if (const char* why = turn_to(std::move(to)); why != nullptr)
      lines.add(APO_LOG_LEVEL_WARNING, why);
    return S_OK;
  });
  lines.write(faces().log);
  return got;
}

const char* effect_object::tell(const host::standing& to) noexcept {
  try {
    const auto why = the_effect.turn(room_, to);
    return why ? describe(*why) : nullptr;
  } catch (const std::bad_alloc&) {
    return "there was no memory to turn a knob";
  } catch (...) {
    return "the effect threw";
  }
}

const char* effect_object::turn_to(settings_state&& to) noexcept {
  const bool shown = shown_on();
  now_ = std::move(to); // whatever can be heard now: the next lock begins with it
  const char* why = nullptr;
  if (room_ != nullptr && !refused_) {
    why = tell(now_.standing());
    if (why == nullptr) {
      std::ranges::copy(now_.knobs, played_.begin());
    } else {
      // The knobs stay, and what is beside them still counts: above all, off. It takes no
      // memory (`running::turn`).
      host::standing beside = now_.standing();
      beside.knobs = played_;
      (void)tell(beside);
    }
  }
  if (shown != shown_on())
    signal_lists();
  return why;
}

HRESULT effect_object::reload() noexcept {
  const engine_faces theirs = faces();
  if (theirs.store == nullptr)
    return S_FALSE;
  lines_to_log lines;
  const HRESULT read = guarded([&] {
    std::uint64_t mine = 0;
    {
      const holding held(lock_);
      mine = ++reads_;
    }
    settings_state to(the_effect.dials);
    if (const HRESULT got = read_settings(*theirs.store, id_, the_effect.dials, to); FAILED(got))
      return got;
    const holding held(lock_);
    if (mine < newest_read_)
      return S_OK; // one that began later was faster
    newest_read_ = mine;
    if (const char* why = turn_to(std::move(to)); why != nullptr)
      lines.add(APO_LOG_LEVEL_WARNING, why);
    return S_OK;
  });
  if (FAILED(read))
    lines.add(APO_LOG_LEVEL_WARNING, "the stored settings cannot be used",
              static_cast<DWORD>(read));
  lines.write(theirs.log);
  return read;
}

HRESULT effect_object::GetApoNotificationRegistrationInfo(APO_NOTIFICATION_DESCRIPTOR** out,
                                                          DWORD* count) noexcept {
  if (out == nullptr || count == nullptr)
    return E_POINTER;
  *out = nullptr;
  *count = 0;
  const engine_faces theirs = faces();
  if (theirs.store == nullptr)
    return S_OK; // nothing can change
  auto* const one = static_cast<APO_NOTIFICATION_DESCRIPTOR*>(
      CoTaskMemAlloc(sizeof(APO_NOTIFICATION_DESCRIPTOR)));
  if (one == nullptr)
    return E_OUTOFMEMORY;
  *one = {};
  one->type = APO_NOTIFICATION_TYPE_SYSTEM_EFFECTS_PROPERTY_CHANGE;
  one->audioSystemEffectsPropertyChange = {.device = theirs.device, .propertyStoreContext = id_};
  theirs.device->AddRef(); // the caller's
  *out = one;
  *count = 1;
  (void)reload(); // nobody told of what was stored since `Initialize`
  return S_OK;
}

void effect_object::HandleNotification(APO_NOTIFICATION* what) noexcept {
  if (what == nullptr || what->type != APO_NOTIFICATION_TYPE_SYSTEM_EFFECTS_PROPERTY_CHANGE ||
      what->audioSystemEffectsPropertyChange.propertyStoreContext != id_)
    return;
  const DWORD key = what->audioSystemEffectsPropertyChange.propertyKey.pid;
  if (key == question_key)
    answer();
  else if (key < question_key) // behind it are the answers, which change no setting
    (void)reload();
}

void effect_object::answer() noexcept {
  const engine_faces theirs = faces();
  if (theirs.store == nullptr)
    return;
  // First the question: the numbers are then no older than it.
  const std::uint64_t question = read_question(*theirs.store, id_);
  if (question == 0)
    return;
  std::optional<room_now> now;
  unsigned place = 0;
  {
    const holding held(lock_);
    if (room_ != nullptr && answers_at_) {
      now = the_effect.now(room_);
      place = *answers_at_;
    }
  }
  if (!now)
    return;
  if (const HRESULT told = write_answer(*theirs.store, id_, place, question, *now); FAILED(told)) {
    lines_to_log lines;
    lines.add(APO_LOG_LEVEL_WARNING, "it cannot answer how much room it leaves",
              static_cast<DWORD>(told));
    lines.write(theirs.log);
  }
}
} // namespace vtr::audio_effect::windows
