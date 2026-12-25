// An audio engine for tests; contracts in vtr/audio_effect/testing/engine.hpp.
#include "testing_engine.hpp"

#include <cmath>
#include <vtr/core/panic.hpp>

namespace vtr::audio_effect::testing {
namespace {
void check(HRESULT got) {
  if (got == E_OUTOFMEMORY)
    throw std::bad_alloc(); // NOLINT: what the standard library throws for it
  if (FAILED(got))
    raise<state_conflict>(engine_error::refused);
}
// In the finished file, whatever the linker was told.
bool has_manifest(HMODULE dll) {
  bool has = false;
  EnumResourceNamesA(
      dll, MAKEINTRESOURCEA(24), // RT_MANIFEST
      [](HMODULE, LPCSTR, LPSTR, LONG_PTR to) -> BOOL {
        *reinterpret_cast<bool*>(to) = true;
        return FALSE;
      },
      reinterpret_cast<LONG_PTR>(&has));
  return has;
}
} // namespace

engine::inside::inside(HMODULE code, get_class factory, const GUID& whose)
    : id(whose), device(whose), devices(device), services(log), watch(code) {
  windows::reference<IClassFactory> made;
  if (FAILED(factory(id, __uuidof(IClassFactory), made.any())))
    raise<invalid_argument>(engine_error::no_effect);
  check(made->CreateInstance(&object, __uuidof(IUnknown), object.inner.any()));
  apo = face<IAudioProcessingObject>();
  rt = face<IAudioProcessingObjectRT>();
  configuration = face<IAudioProcessingObjectConfiguration>();
  effects = face<IAudioSystemEffects3>();
  notifications = face<IAudioProcessingObjectNotifications>();
  if (!apo || !rt || !configuration || !effects || !notifications)
    raise<invalid_argument>(engine_error::no_effect);
  APOInitSystemEffects3 how{};
  how.APOInit = {.cbSize = sizeof how, .clsid = id};
  how.pServiceProvider = &services;
  how.pDeviceCollection = &devices;
  how.nSoftwareIoDeviceInCollection = fake_devices::software_place;
  check(apo->Initialize(sizeof how, reinterpret_cast<BYTE*>(&how)));

  // What it wants to hear of: the changes in its store.
  APO_NOTIFICATION_DESCRIPTOR* wanted = nullptr;
  DWORD count = 0;
  check(notifications->GetApoNotificationRegistrationInfo(&wanted, &count));
  for (DWORD i = 0; i < count; ++i)
    if (wanted[i].type == APO_NOTIFICATION_TYPE_SYSTEM_EFFECTS_PROPERTY_CHANGE) {
      const auto& changes = wanted[i].audioSystemEffectsPropertyChange;
      device.store.changed = [this, whom = changes.propertyStoreContext](const PROPERTYKEY& key) {
        APO_NOTIFICATION told{};
        told.type = APO_NOTIFICATION_TYPE_SYSTEM_EFFECTS_PROPERTY_CHANGE;
        told.audioSystemEffectsPropertyChange = {.endpoint = &device,
                                                 .propertyStoreContext = whom,
                                                 .propertyStoreType =
                                                     AUDIO_SYSTEMEFFECTS_PROPERTYSTORE_TYPE_USER,
                                                 .propertyStore = nullptr,
                                                 .propertyKey = key};
        notifications->HandleNotification(&told);
      };
      changes.device->Release();
    }
  CoTaskMemFree(wanted);
}
engine::inside::~inside() { device.store.changed = nullptr; }

engine::engine(inside* made) : in_(made) {}
engine::engine(const char* dll, const char* id) : in_(nullptr) {
  struct library { // let go of when something below throws
    HMODULE at;
    ~library() {
      if (at != nullptr)
        FreeLibrary(at);
    }
  } loaded{LoadLibraryExA(dll, nullptr,
                          LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)};
  if (loaded.at == nullptr) // a path: Windows searches no folder for it
    loaded.at = LoadLibraryA(dll);
  if (loaded.at == nullptr)
    raise<invalid_argument>(engine_error::no_dll);
  const auto factory = reinterpret_cast<get_class>(
      reinterpret_cast<void*>(GetProcAddress(loaded.at, "DllGetClassObject")));
  const auto whose = host::read_id(id);
  if (factory == nullptr || !whose)
    raise<invalid_argument>(engine_error::no_effect);
  if (has_manifest(loaded.at))
    raise<invalid_argument>(engine_error::manifest);
  in_ = new inside(loaded.at, factory, windows::guid_of(*whose));
  in_->dll = std::exchange(loaded.at, nullptr);
}
engine::~engine() {
  stop();
  const HMODULE dll = in_->dll;
  delete in_;
  if (dll != nullptr)
    FreeLibrary(dll);
}

void engine::start(audio::form like, unsigned most_frames) {
  stop();
  const wave_format sound{.rate = static_cast<std::uint32_t>(like.rate),
                          .channels = static_cast<std::uint16_t>(like.channels),
                          .float32 = true};
  windows::float_media_type format(sound);
  windows::reference<IAudioMediaType> taken;
  check(in_->apo->IsOutputFormatSupported(nullptr, &format, taken.out()));
  taken = {};
  check(in_->apo->IsInputFormatSupported(&format, &format, taken.out()));
  taken = {};
  APO_CONNECTION_DESCRIPTOR from{.Type = APO_CONNECTION_BUFFER_TYPE_EXTERNAL,
                                 .pBuffer = 0,
                                 .u32MaxFrameCount = most_frames,
                                 .pFormat = &format,
                                 .u32Signature = APO_CONNECTION_DESCRIPTOR_SIGNATURE};
  APO_CONNECTION_DESCRIPTOR to = from, *in = &from, *out = &to;
  check(in_->configuration->LockForProcess(1, &in, 1, &out));
  in_->channels = like.channels;
  in_->most_frames = most_frames;
}
void engine::stop() {
  if (std::exchange(in_->channels, 0) != 0)
    (void)in_->configuration->UnlockForProcess();
}

bool engine::process(std::span<float> block, bool silent) {
  VTR_ASSERT(in_->channels != 0 && block.size() % in_->channels == 0);
  VTR_ASSERT(block.size() / in_->channels <= in_->most_frames);
  APO_CONNECTION_PROPERTY from{.pBuffer = reinterpret_cast<UINT_PTR>(block.data()),
                               .u32ValidFrameCount =
                                   static_cast<UINT32>(block.size() / in_->channels),
                               .u32BufferFlags = silent ? BUFFER_SILENT : BUFFER_VALID,
                               .u32Signature = APO_CONNECTION_PROPERTY_SIGNATURE};
  APO_CONNECTION_PROPERTY to = from, *in = &from, *out = &to;
  to.u32ValidFrameCount = 0;
  if (in_->watching)
    in_->watch.arm();
  in_->rt->APOProcess(1, &in, 1, &out);
  in_->watch.disarm();
  return to.u32BufferFlags == BUFFER_SILENT;
}

double engine::delay_ms() const {
  HNSTIME time = 0;
  check(in_->apo->GetLatency(&time));
  return static_cast<double>(time) / 10'000;
}
IAudioSystemEffectsPropertyStore& engine::store() noexcept { return in_->device.store; }

bool engine::shown_on() const {
  GUID* shown = nullptr;
  UINT count = 0;
  check(in_->effects->GetEffectsList(&shown, &count, nullptr));
  CoTaskMemFree(shown);
  return count != 0;
}
bool engine::can_switch() const {
  AUDIO_SYSTEMEFFECT* shown = nullptr;
  UINT count = 0;
  check(in_->effects->GetControllableSystemEffectsList(&shown, &count, nullptr));
  const bool can = count != 0 && shown->canSetState != FALSE;
  CoTaskMemFree(shown);
  return can;
}
void engine::switch_to(bool on) {
  check(in_->effects->SetAudioSystemEffectState(in_->id, on ? AUDIO_SYSTEMEFFECT_STATE_ON
                                                            : AUDIO_SYSTEMEFFECT_STATE_OFF));
}
void engine::watch(bool on) noexcept { in_->watching = on; }
std::vector<std::string> engine::log() const { return in_->log.lines(); }
IUnknown& engine::object() noexcept { return in_->object; }
} // namespace vtr::audio_effect::testing
