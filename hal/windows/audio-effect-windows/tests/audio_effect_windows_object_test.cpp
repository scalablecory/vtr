// The effect's object, called through its interfaces as Windows' audio engine calls them, and
// in every order that it should not (decision 0254, the table of the methods).
#include <vtr/audio/limiter.hpp>
#include <vtr/audio_effect/effect.hpp>
#include <vtr/testing/testing.hpp>
// Behind vtr's, as they include windows.h:
#include "../src/effect_object.hpp"
#include "../src/testing_engine.hpp"
#include <psapi.h>
// Above, the order counts.
#include <algorithm>
#include <cmath>
#include <functional>
#include <future>
#include <limits>
#include <string_view>
#include <thread>
#include <tuple>
#include <vector>

namespace {
namespace audio = vtr::audio;
namespace fx = vtr::audio_effect;
namespace fake = vtr::audio_effect::testing;
using fx::windows::reference;
using namespace vtr::audio::literals;

// An effect of the program's own that changes nothing, and says where the last chain lies that
// played it.
struct here {
  static inline void* last = nullptr;
  void process(std::span<double>) noexcept { last = this; }
};
// A knob of each kind; a delay, by the limiter; one position in which it throws, one that no
// chain can have, and a pitch that only some rates can have.
struct tint {
  static constexpr fx::about about{
      .id = "0123abCD-4567-89ef-0011-223344556677", .name = "Tint \xc3\xa9", .maker = "Tests"};
  double louder = 6; // decibels
  bool thin = true;
  double at = 200; // Hz
  static constexpr auto knobs =
      fx::knobs(&tint::louder, "louder", -12, 12, &tint::thin, "thin", &tint::at, "at", 100, 40000);
  auto effects() const {
    if (louder == -12)
      throw 1; // NOLINT: whatever an effect's page may throw
    return std::tuple{audio::high_pass(audio::hertz(thin ? at : 20)),
                      audio::gain(audio::decibels(louder)),
                      audio::limiter{.ceiling = audio::decibels(louder == 11 ? 500 : 0)}, here{}};
  }
};
constexpr GUID id{0x0123abcd, 0x4567, 0x89ef, {0, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77}};
constexpr unsigned late = 88; // frames of delay at 48000

auto chain_of(tint how) {
  return std::apply([](auto... each) { return audio::chain{audio::stereo(48000), each...}; },
                    how.effects());
}
// So quiet that the limiter never works, unless a level is given: what it does depends on all
// that it heard before.
std::vector<float> noise(std::size_t samples, float level = 0.05F) {
  std::vector<float> made(samples);
  std::uint32_t state = 1;
  for (float& sample : made) {
    state = state * 1664525u + 1013904223u;
    sample = static_cast<float>(static_cast<std::int32_t>(state)) * 0x1p-31F * level;
  }
  return made;
}

// A format as an engine hands it, whose every field a test may set.
struct media_type final : fake::counted<IAudioMediaType> {
  explicit media_type(unsigned rate = 48000, unsigned channels = 2, bool real = true) {
    wave.Format = {.wFormatTag = WAVE_FORMAT_EXTENSIBLE,
                   .nChannels = static_cast<WORD>(channels),
                   .nSamplesPerSec = rate,
                   .nAvgBytesPerSec = rate * channels * 4,
                   .nBlockAlign = static_cast<WORD>(channels * 4),
                   .wBitsPerSample = 32,
                   .cbSize = 22};
    wave.Samples.wValidBitsPerSample = 32;
    wave.dwChannelMask = 3;
    wave.SubFormat = {real ? 3ul : 1ul, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
  }
  STDMETHODIMP IsCompressedFormat(BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP IsEqual(IAudioMediaType*, DWORD*) override { return E_NOTIMPL; }
  STDMETHODIMP_(const WAVEFORMATEX*) GetAudioFormat() override {
    fake::called_through("GetAudioFormat");
    return none ? nullptr : &wave.Format;
  }
  STDMETHODIMP GetUncompressedAudioFormat(UNCOMPRESSEDAUDIOFORMAT*) override { return E_NOTIMPL; }
  WAVEFORMATEXTENSIBLE wave{};
  bool none = false;
};

// One object within the engine's, not initialized, with an output beside it.
struct fixture {
  fixture() {
    reference<IClassFactory> factory;
    REQUIRE(DllGetClassObject(id, __uuidof(IClassFactory), factory.any()) == S_OK);
    REQUIRE(factory->CreateInstance(&object, __uuidof(IUnknown), object.inner.any()) == S_OK);
  }
  template <class Face>
  reference<Face> face() {
    reference<Face> made;
    REQUIRE(object.QueryInterface(__uuidof(Face), made.any()) == S_OK);
    return made;
  }
  HRESULT initialize() {
    APOInitSystemEffects3 how{};
    how.APOInit = {.cbSize = sizeof how, .clsid = id};
    how.pServiceProvider = &services;
    how.pDeviceCollection = &devices;
    how.nSoftwareIoDeviceInCollection = fake::fake_devices::software_place;
    return face<IAudioProcessingObject>()->Initialize(sizeof how, reinterpret_cast<BYTE*>(&how));
  }
  HRESULT lock(media_type& in, media_type& out, unsigned most_in = 2048, unsigned most_out = 2048) {
    APO_CONNECTION_DESCRIPTOR a{APO_CONNECTION_BUFFER_TYPE_EXTERNAL, 0, most_in, &in,
                                APO_CONNECTION_DESCRIPTOR_SIGNATURE};
    APO_CONNECTION_DESCRIPTOR b{APO_CONNECTION_BUFFER_TYPE_EXTERNAL, 0, most_out, &out,
                                APO_CONNECTION_DESCRIPTOR_SIGNATURE};
    APO_CONNECTION_DESCRIPTOR *pa = &a, *pb = &b;
    return face<IAudioProcessingObjectConfiguration>()->LockForProcess(1, &pa, 1, &pb);
  }
  HRESULT lock(unsigned rate = 48000, unsigned channels = 2) {
    media_type type(rate, channels);
    const HRESULT got = lock(type, type);
    CHECK_EQ(type.count.load(), 1u); // it keeps no reference
    return got;
  }
  HRESULT unlock() { return face<IAudioProcessingObjectConfiguration>()->UnlockForProcess(); }
  void registers() { // as Windows does it, which then would tell of changes
    APO_NOTIFICATION_DESCRIPTOR* wanted = nullptr;
    DWORD count = 0;
    REQUIRE(face<IAudioProcessingObjectNotifications>()->GetApoNotificationRegistrationInfo(
                &wanted, &count) == S_OK);
    REQUIRE(count == 1);
    wanted->audioSystemEffectsPropertyChange.device->Release();
    CoTaskMemFree(wanted);
  }
  // Every audio call of these tests: one that calls Windows ends the program, unless another
  // thread is at work in it.
  bool watched = true;
  void audio_call(APO_CONNECTION_PROPERTY& in, APO_CONNECTION_PROPERTY& out) {
    static fake::import_watch watch(GetModuleHandleW(nullptr));
    const auto rt = face<IAudioProcessingObjectRT>();
    APO_CONNECTION_PROPERTY *a = &in, *b = &out;
    if (watched)
      watch.arm();
    rt->APOProcess(1, &a, 1, &b);
    watch.disarm();
  }
  APO_BUFFER_FLAGS play(const float* in, float* out, std::size_t frames,
                        APO_BUFFER_FLAGS flags = BUFFER_VALID) {
    APO_CONNECTION_PROPERTY a{reinterpret_cast<UINT_PTR>(in), static_cast<UINT32>(frames), flags,
                              APO_CONNECTION_PROPERTY_SIGNATURE};
    APO_CONNECTION_PROPERTY b{reinterpret_cast<UINT_PTR>(out), 0, BUFFER_INVALID,
                              APO_CONNECTION_PROPERTY_SIGNATURE};
    audio_call(a, b);
    CHECK_EQ(b.u32ValidFrameCount, frames);
    return b.u32BufferFlags;
  }
  void store(DWORD key, bool on) {
    PROPVARIANT value{};
    value.vt = VT_BOOL;
    value.boolVal = on ? VARIANT_TRUE : VARIANT_FALSE;
    device.store.store({{{id, key}, value}});
  }
  void store(DWORD key, double number) {
    PROPVARIANT value{};
    value.vt = VT_R8;
    value.dblVal = number;
    device.store.store({{{id, key}, value}});
  }
  // As Windows does it after a change in the store.
  void
  tell(const GUID& whose = id,
       APO_NOTIFICATION_TYPE what = APO_NOTIFICATION_TYPE_SYSTEM_EFFECTS_PROPERTY_CHANGE,
       AUDIO_SYSTEMEFFECTS_PROPERTYSTORE_TYPE which = AUDIO_SYSTEMEFFECTS_PROPERTYSTORE_TYPE_USER) {
    APO_NOTIFICATION told{};
    told.type = what;
    told.audioSystemEffectsPropertyChange.propertyStoreContext = whose;
    told.audioSystemEffectsPropertyChange.propertyStoreType = which;
    face<IAudioProcessingObjectNotifications>()->HandleNotification(&told);
  }
  // What Windows shows: {in the list, state on, can be switched}.
  std::tuple<bool, bool, bool> shown(HANDLE listed_changed = nullptr,
                                     HANDLE states_changed = nullptr) {
    const auto effects = face<IAudioSystemEffects3>();
    GUID* ids = nullptr;
    AUDIO_SYSTEMEFFECT* states = nullptr;
    UINT listed = 0, controllable = 0;
    REQUIRE(effects->GetEffectsList(&ids, &listed, listed_changed) == S_OK);
    REQUIRE(effects->GetControllableSystemEffectsList(&states, &controllable, states_changed) ==
            S_OK);
    REQUIRE(controllable == 1);
    CHECK(states->id == id);
    CHECK(listed == 0 || *ids == id);
    const std::tuple made{listed == 1, states->state == AUDIO_SYSTEMEFFECT_STATE_ON,
                          states->canSetState != FALSE};
    CoTaskMemFree(ids);
    CoTaskMemFree(states);
    return made;
  }
  bool logged(std::string_view what) {
    for (const auto& line : log.lines())
      if (line.find(what) != std::string::npos)
        return true;
    return false;
  }

  fake::fake_device device{id};
  fake::fake_devices devices{device};
  fake::fake_log log;
  fake::fake_services services{log};
  fake::around object;
};
// The sound of an effect that began with these settings, after a second.
std::vector<float> settled(tint how, double strength, const std::vector<float>& in) {
  auto chain = chain_of(how);
  chain.set_strength(strength);
  auto first = noise(96000), sound = in;
  chain.process(first);
  chain.process(sound);
  return sound;
}
// Plays a second, so that every glide is over, and then `in`.
std::vector<float> settled(fixture& f, const std::vector<float>& in) {
  auto first = noise(96000), sound = in;
  for (std::size_t at = 0; at < first.size(); at += 960)
    f.play(&first[at], &first[at], 480);
  f.play(sound.data(), sound.data(), sound.size() / 2);
  return sound;
}
float apart(const std::vector<float>& a, const std::vector<float>& b) {
  float most = 0;
  for (std::size_t i = 0; i < a.size(); ++i)
    most = std::fmax(most, std::fabs(a[i] - b[i]));
  return most;
}
} // namespace
VTR_AUDIO_EFFECT(tint)

TEST_CASE("object: the factory knows its one class, and the DLL may go when nothing lives") {
  void* got = &got;
  CHECK(DllGetClassObject(GUID{}, __uuidof(IClassFactory), &got) == CLASS_E_CLASSNOTAVAILABLE);
  CHECK(got == nullptr);
  CHECK(DllGetClassObject(id, __uuidof(IClassFactory), nullptr) == E_POINTER);
  CHECK(DllGetClassObject(id, __uuidof(IAudioProcessingObject), &got) == E_NOINTERFACE);
  reference<IClassFactory> factory;
  REQUIRE(DllGetClassObject(id, __uuidof(IClassFactory), factory.any()) == S_OK);
  CHECK(DllCanUnloadNow() == S_OK);
  CHECK(factory->LockServer(TRUE) == S_OK);
  CHECK(DllCanUnloadNow() == S_FALSE);
  CHECK(factory->LockServer(FALSE) == S_OK);
  CHECK(DllCanUnloadNow() == S_OK);
  CHECK(factory->CreateInstance(nullptr, __uuidof(IUnknown), nullptr) == E_POINTER);
  CHECK(factory->CreateInstance(nullptr, __uuidof(IClassFactory), &got) == E_NOINTERFACE);
  CHECK(got == nullptr);
  CHECK(DllCanUnloadNow() == S_OK); // the object that nobody took is gone
  fake::around outer;
  CHECK(factory->CreateInstance(&outer, __uuidof(IAudioProcessingObject), &got) ==
        CLASS_E_NOAGGREGATION);
}

TEST_CASE("object: within the engine's object every face leads to that one, and counts there") {
  fixture f;
  CHECK(DllCanUnloadNow() == S_FALSE);
  const IID all[]{__uuidof(IAudioProcessingObject),
                  __uuidof(IAudioProcessingObjectRT),
                  __uuidof(IAudioProcessingObjectConfiguration),
                  __uuidof(IAudioSystemEffects),
                  __uuidof(IAudioSystemEffects2),
                  __uuidof(IAudioSystemEffects3),
                  __uuidof(IAudioProcessingObjectNotifications)};
  for (const IID& iid : all) {
    reference<IUnknown> face, whole;
    REQUIRE(f.object.QueryInterface(iid, face.any()) == S_OK);
    CHECK_EQ(f.object.count.load(), 2u);
    REQUIRE(face->QueryInterface(__uuidof(IUnknown), whole.any()) == S_OK);
    CHECK(whole.get() == &f.object);
  }
  CHECK_EQ(f.object.count.load(), 1u);
  void* got = &got;
  CHECK(f.object.inner->QueryInterface(__uuidof(IClassFactory), &got) == E_NOINTERFACE);
  CHECK(got == nullptr);
  CHECK(f.object.inner->QueryInterface(__uuidof(IUnknown), nullptr) == E_POINTER);
  f.object.inner = {};
  CHECK(DllCanUnloadNow() == S_OK);
}

TEST_CASE("object: alone it counts for itself") {
  reference<IClassFactory> factory;
  REQUIRE(DllGetClassObject(id, __uuidof(IClassFactory), factory.any()) == S_OK);
  reference<IAudioProcessingObject> one;
  REQUIRE(factory->CreateInstance(nullptr, __uuidof(IAudioProcessingObject), one.any()) == S_OK);
  reference<IAudioProcessingObjectRT> other;
  REQUIRE(one->QueryInterface(__uuidof(IAudioProcessingObjectRT), other.any()) == S_OK);
  one = {};
  CHECK(DllCanUnloadNow() == S_FALSE);
  CHECK_EQ(other->CalcInputFrames(77), 77u);
  CHECK_EQ(other->CalcOutputFrames(78), 78u);
  other = {};
  CHECK(DllCanUnloadNow() == S_OK);
}

TEST_CASE("object: it says its name, its version and its one input and output") {
  fixture f;
  const auto apo = f.face<IAudioProcessingObject>();
  CHECK(apo->GetRegistrationProperties(nullptr) == E_POINTER);
  APO_REG_PROPERTIES* is = nullptr;
  REQUIRE(apo->GetRegistrationProperties(&is) == S_OK);
  CHECK(is->clsid == id);
  CHECK(std::wstring_view(is->szFriendlyName) == L"Tint \x00e9");
  CHECK(std::wstring_view(is->szCopyrightInfo) == L"Tests");
  CHECK_EQ(is->u32MajorVersion, 1u);
  CHECK_EQ(is->u32MinorVersion, 0u);
  CHECK_EQ(static_cast<int>(is->Flags), 15); // in place, and all three must match
  CHECK_EQ(is->u32MinInputConnections, 1u);
  CHECK_EQ(is->u32MaxInputConnections, 1u);
  CHECK_EQ(is->u32MinOutputConnections, 1u);
  CHECK_EQ(is->u32MaxOutputConnections, 1u);
  CHECK_EQ(is->u32NumAPOInterfaces, 1u);
  CHECK(is->iidAPOInterfaceList[0] == __uuidof(IAudioProcessingObject));
  CoTaskMemFree(is);
}

TEST_CASE("object: Initialize takes the structures of each Windows, once") {
  const auto with = [](UINT32 size, UINT32 says, const GUID& whose) {
    fixture f;
    std::vector<BYTE> bytes(size);
    const APOInitBaseStruct base{.cbSize = says, .clsid = whose};
    std::memcpy(bytes.data(), &base, std::min(sizeof base, bytes.size()));
    return f.face<IAudioProcessingObject>()->Initialize(size, bytes.data());
  };
  constexpr UINT32 base = sizeof(APOInitBaseStruct);
  CHECK(with(base, base, id) == S_OK);
  CHECK(with(sizeof(APOInitSystemEffects2), sizeof(APOInitSystemEffects2), id) == S_OK);
  CHECK(with(base - 1, base - 1, id) == E_INVALIDARG);
  CHECK(with(base, base + 1, id) == E_INVALIDARG);
  CHECK(with(base, base, GUID{}) == APOERR_INVALID_APO_CLSID);
  fixture f;
  const auto apo = f.face<IAudioProcessingObject>();
  BYTE one = 0;
  CHECK(apo->Initialize(0, &one) == E_INVALIDARG);
  CHECK(apo->Initialize(1, nullptr) == E_INVALIDARG);
  CHECK(apo->Initialize(0, nullptr) == S_OK);
  CHECK(apo->Initialize(0, nullptr) == APOERR_ALREADY_INITIALIZED);
  CHECK(f.initialize() == APOERR_ALREADY_INITIALIZED);
}

TEST_CASE("object: Windows 10's structure is not read as Windows 11's, though it is larger") {
  fixture f;
  APOInitSystemEffects3 how{}; // what would be found by who reads it so
  how.APOInit = {.cbSize = sizeof(APOInitSystemEffects2), .clsid = id};
  how.pServiceProvider = &f.services;
  how.pDeviceCollection = &f.devices;
  how.nSoftwareIoDeviceInCollection = fake::fake_devices::software_place;
  static_assert(sizeof(APOInitSystemEffects2) > sizeof how);
  std::vector<BYTE> bytes(sizeof(APOInitSystemEffects2));
  std::memcpy(bytes.data(), &how, sizeof how);
  CHECK(f.face<IAudioProcessingObject>()->Initialize(static_cast<UINT32>(bytes.size()),
                                                     bytes.data()) == S_OK);
  CHECK_EQ(f.device.store.count.load(), 1u);
  CHECK_EQ(f.log.count.load(), 1u);
}

TEST_CASE("object: an output without a store is no failure, and the log says it") {
  APOInitSystemEffects3 how{};
  how.APOInit = {.cbSize = sizeof how, .clsid = id};
  for (int what = 0; what < 3; ++what) {
    fixture f;
    fake::fake_device other{GUID{}}; // it has none for this effect
    fake::fake_devices others{other};
    how.pServiceProvider = &f.services;
    how.pDeviceCollection = what == 0 ? nullptr : what == 1 ? &others : &f.devices;
    f.devices.empty = what == 2;
    CHECK(f.face<IAudioProcessingObject>()->Initialize(sizeof how, reinterpret_cast<BYTE*>(&how)) ==
          S_OK);
    CHECK(f.logged("no stored settings"));
    APO_NOTIFICATION_DESCRIPTOR* wanted = nullptr;
    DWORD count = 7;
    CHECK(f.face<IAudioProcessingObjectNotifications>()->GetApoNotificationRegistrationInfo(
              &wanted, &count) == S_OK);
    CHECK_EQ(count, 0u);
    CHECK(f.lock() == S_OK);
    // Its switch works all the same.
    CHECK(f.face<IAudioSystemEffects3>()->SetAudioSystemEffectState(
              id, AUDIO_SYSTEMEFFECT_STATE_OFF) == S_OK);
    CHECK(!std::get<1>(f.shown()));
  }
}

TEST_CASE("object: float32 is taken, and offered in place of anything else") {
  fixture f;
  const auto apo = f.face<IAudioProcessingObject>();
  for (const bool input : {true, false}) {
    const auto ask = [&](media_type* other, media_type* asked, IAudioMediaType** out) {
      return input ? apo->IsInputFormatSupported(other, asked, out)
                   : apo->IsOutputFormatSupported(other, asked, out);
    };
    media_type good, whole(48000, 2, false);
    IAudioMediaType* got = nullptr;
    CHECK(ask(nullptr, &good, &got) == S_OK);
    CHECK(got == &good);
    CHECK_EQ(good.count.load(), 2u);
    got->Release();
    CHECK(ask(&good, &good, &got) == S_OK);
    got->Release();
    CHECK(ask(nullptr, nullptr, &got) == E_POINTER);
    CHECK(ask(nullptr, &good, nullptr) == E_POINTER);

    REQUIRE(ask(&good, &whole, &got) == S_FALSE);
    REQUIRE(got != nullptr);
    const auto is = fx::windows::read_media_type(got);
    REQUIRE(is.has_value());
    CHECK(*is == fx::wave_format{.rate = 48000, .channels = 2, .float32 = true, .speakers = 3});
    // What it offers, it takes.
    IAudioMediaType* again = nullptr;
    CHECK(input ? apo->IsInputFormatSupported(nullptr, got, &again) == S_OK
                : apo->IsOutputFormatSupported(nullptr, got, &again) == S_OK);
    CHECK(again == got);
    again->Release();
    CHECK_EQ(got->Release(), 0u);

    media_type none, faster(44100), wider(48000, 6);
    none.none = true;
    for (media_type* bad : {&none, &faster, &wider}) {
      got = &good;
      CHECK(ask(&good, bad, &got) == APOERR_FORMAT_NOT_SUPPORTED);
      CHECK(got == nullptr);
    }
    // Beside a side of integers, integers get the offer, and floats are what it would be.
    REQUIRE(ask(&whole, &whole, &got) == S_FALSE);
    CHECK(fx::windows::read_media_type(got) == *is);
    got->Release();
    CHECK(ask(&whole, &good, &got) == APOERR_FORMAT_NOT_SUPPORTED);
    CHECK(ask(&none, &good, &got) == APOERR_FORMAT_NOT_SUPPORTED);
    CHECK(ask(&none, &whole, &got) == APOERR_FORMAT_NOT_SUPPORTED);
    media_type whole_faster(44100, 2, false);
    CHECK(ask(&whole, &whole_faster, &got) == APOERR_FORMAT_NOT_SUPPORTED);
  }
}

TEST_CASE("object: the format that it offers answers as one of Windows' would") {
  auto* const type = new (std::nothrow) fx::windows::float_media_type(
      {.rate = 44100, .channels = 6, .float32 = true, .speakers = 0x3f});
  BOOL compressed = TRUE;
  CHECK(type->IsCompressedFormat(&compressed) == S_OK);
  CHECK(compressed == FALSE);
  CHECK(type->IsCompressedFormat(nullptr) == E_POINTER);
  UNCOMPRESSEDAUDIOFORMAT plain{};
  CHECK(type->GetUncompressedAudioFormat(&plain) == S_OK);
  CHECK(type->GetUncompressedAudioFormat(nullptr) == E_POINTER);
  CHECK_EQ(plain.guidFormatType.Data1, 3u);
  CHECK_EQ(plain.dwSamplesPerFrame, 6u);
  CHECK_EQ(plain.dwBytesPerSampleContainer, 4u);
  CHECK_EQ(plain.dwValidBitsPerSample, 32u);
  CHECK_EQ(plain.fFramesPerSecond, 44100.0F);
  CHECK_EQ(plain.dwChannelMask, 0x3fu);
  media_type same(44100, 6), other(48000, 6);
  same.wave.dwChannelMask = 0x3f;
  DWORD flags = 1;
  CHECK(type->IsEqual(&same, &flags) == S_OK);
  CHECK_EQ(flags, 14u);
  CHECK(type->IsEqual(&other, &flags) == S_FALSE);
  CHECK_EQ(flags, 0u);
  CHECK(type->IsEqual(nullptr, &flags) == E_POINTER);
  void* got = nullptr;
  CHECK(type->QueryInterface(__uuidof(IClassFactory), &got) == E_NOINTERFACE);
  CHECK(type->QueryInterface(__uuidof(IUnknown), nullptr) == E_POINTER);
  CHECK_EQ(type->Release(), 0u);
}

TEST_CASE("object: locking is refused for connections and sides that do not fit") {
  fixture f;
  const auto configuration = f.face<IAudioProcessingObjectConfiguration>();
  REQUIRE(f.initialize() == S_OK);
  media_type good, whole(48000, 2, false), faster(44100), wider(48000, 6), none;
  none.none = true;
  APO_CONNECTION_DESCRIPTOR one{APO_CONNECTION_BUFFER_TYPE_EXTERNAL, 0, 480, &good,
                                APO_CONNECTION_DESCRIPTOR_SIGNATURE};
  APO_CONNECTION_DESCRIPTOR* side = &one;
  APO_CONNECTION_DESCRIPTOR* missing = nullptr;
  CHECK(configuration->LockForProcess(1, nullptr, 1, &side) == E_POINTER);
  CHECK(configuration->LockForProcess(1, &side, 1, nullptr) == E_POINTER);
  CHECK(configuration->LockForProcess(1, &missing, 1, &side) == E_POINTER);
  CHECK(configuration->LockForProcess(1, &side, 1, &missing) == E_POINTER);
  CHECK(configuration->LockForProcess(2, &side, 1, &side) == APOERR_NUM_CONNECTIONS_INVALID);
  CHECK(configuration->LockForProcess(1, &side, 0, &side) == APOERR_NUM_CONNECTIONS_INVALID);
  for (media_type* bad : {&whole, &faster, &wider, &none}) {
    CHECK(f.lock(good, *bad) == APOERR_INVALID_CONNECTION_FORMAT);
    CHECK(f.lock(*bad, good) == APOERR_INVALID_CONNECTION_FORMAT);
  }
  CHECK(f.lock(good, good, 481, 480) == APOERR_INVALID_OUTPUT_MAXFRAMECOUNT);
  CHECK(f.unlock() == APOERR_ALREADY_UNLOCKED);
}

TEST_CASE("object: a format is locked and unlocked in turn, as often as the engine likes") {
  fixture f;
  const auto apo = f.face<IAudioProcessingObject>();
  media_type good;
  UINT32 channels = 7;
  CHECK(f.lock() == APOERR_NOT_INITIALIZED);
  CHECK(f.unlock() == APOERR_ALREADY_UNLOCKED);
  REQUIRE(f.initialize() == S_OK);
  CHECK(apo->GetInputChannelCount(&channels) == APOERR_NOT_INITIALIZED);
  CHECK(apo->GetInputChannelCount(nullptr) == E_POINTER);
  for (int again = 0; again < 3; ++again) {
    CHECK(f.lock(good, good, 480, 481) == S_OK);
    CHECK(f.lock() == APOERR_APO_LOCKED);
    CHECK(apo->GetInputChannelCount(&channels) == S_OK);
    CHECK_EQ(channels, 2u);
    CHECK(apo->Reset() == S_OK);
    CHECK(f.unlock() == S_OK);
    CHECK(f.unlock() == APOERR_ALREADY_UNLOCKED);
  }
}

TEST_CASE("object: blocks of every size, in one buffer or two, are the chain's bit for bit") {
  const auto in = noise(2 * 6000);
  auto want = in;
  auto chain = chain_of({});
  chain.process(want);
  for (const std::size_t frames : {1, 2, 63, 64, 65, 441, 480, 2048})
    for (const bool one_buffer : {true, false}) {
      fixture f;
      REQUIRE(f.initialize() == S_OK);
      REQUIRE(f.lock() == S_OK);
      auto sound = in;
      std::vector<float> other(in.size(), 9.0F);
      for (std::size_t at = 0; at < 6000; at += frames) {
        const std::size_t now = std::min<std::size_t>(frames, 6000 - at);
        CHECK(f.play(&sound[2 * at], one_buffer ? &sound[2 * at] : &other[2 * at], now) ==
              BUFFER_VALID);
      }
      CHECK((one_buffer ? sound : other) == want);
      if (!one_buffer)
        CHECK(sound == in); // the input is not written to
    }
}

TEST_CASE("object: the delay is told while a format is locked") {
  fixture f;
  const auto apo = f.face<IAudioProcessingObject>();
  HNSTIME time = 7;
  REQUIRE(f.initialize() == S_OK);
  CHECK(apo->GetLatency(nullptr) == E_POINTER);
  CHECK(apo->GetLatency(&time) == S_OK);
  CHECK_EQ(time, 0);
  REQUIRE(f.lock() == S_OK);
  CHECK(apo->GetLatency(&time) == S_OK);
  CHECK_EQ(time, 18333); // 88 frames at 48000, in 100 ns
  CHECK(f.unlock() == S_OK);
  CHECK(apo->GetLatency(&time) == S_OK);
  CHECK_EQ(time, 0);
}

TEST_CASE("object: time stamps go with the sound, earlier by the delay") {
  fixture f;
  REQUIRE(f.initialize() == S_OK);
  REQUIRE(f.lock() == S_OK);
  LARGE_INTEGER second{};
  QueryPerformanceFrequency(&second);
  std::vector<float> block(960);
  const auto stamped = [&](UINT32 in_kind, UINT32 out_kind, UINT64 when = 1'000'000'000) {
    APO_CONNECTION_PROPERTY_V2 a{
        {reinterpret_cast<UINT_PTR>(block.data()), 480, BUFFER_VALID, in_kind}, when};
    APO_CONNECTION_PROPERTY_V2 b{
        {reinterpret_cast<UINT_PTR>(block.data()), 0, BUFFER_VALID, out_kind}, 5};
    f.audio_call(a.property, b.property);
    return b.u64QPCTime;
  };
  // A stamp that is smaller than the delay ends at 0.
  for (const UINT64 early : {0, 1})
    CHECK_EQ(
        stamped(APO_CONNECTION_PROPERTY_V2_SIGNATURE, APO_CONNECTION_PROPERTY_V2_SIGNATURE, early),
        0u);
  CHECK_EQ(stamped(APO_CONNECTION_PROPERTY_V2_SIGNATURE, APO_CONNECTION_PROPERTY_V2_SIGNATURE),
           1'000'000'000 - static_cast<std::uint64_t>(second.QuadPart) * late / 48000);
  CHECK_EQ(stamped(APO_CONNECTION_PROPERTY_SIGNATURE, APO_CONNECTION_PROPERTY_V2_SIGNATURE), 5u);
  CHECK_EQ(stamped(APO_CONNECTION_PROPERTY_V2_SIGNATURE, APO_CONNECTION_PROPERTY_SIGNATURE), 5u);
}

TEST_CASE("object: silence gets the tail of the sound, and is silence again when it is over") {
  fixture f;
  REQUIRE(f.initialize() == S_OK);
  REQUIRE(f.lock() == S_OK);
  auto sound = noise(960);
  CHECK(f.play(sound.data(), sound.data(), 480) == BUFFER_VALID);
  const std::vector<float> rubbish(960, 5.0F); // what is in a silent buffer does not count
  CHECK(f.play(rubbish.data(), sound.data(), 480, BUFFER_SILENT) == BUFFER_VALID);
  float most = 0;
  for (const float x : sound)
    most = std::fmax(most, std::fabs(x));
  CHECK(most > 0.01F);
  CHECK(most < 1.01F);
  unsigned blocks = 0;
  while (f.play(rubbish.data(), sound.data(), 480, BUFFER_SILENT) != BUFFER_SILENT && blocks < 5000)
    ++blocks;
  CHECK(blocks > 0);
  CHECK(blocks < 5000);
  CHECK(sound == std::vector<float>(960));
}

TEST_CASE("object: an invalid block stays invalid, and is neither read nor written") {
  fixture f;
  REQUIRE(f.initialize() == S_OK);
  REQUIRE(f.lock() == S_OK);
  const auto in = noise(960);
  std::vector<float> out(960, 3.0F);
  CHECK(f.play(in.data(), out.data(), 480, BUFFER_INVALID) == BUFFER_INVALID);
  CHECK(out == std::vector<float>(960, 3.0F));
  // The next one is as if it had not been there.
  auto want = in;
  auto chain = chain_of({});
  chain.process(want);
  CHECK(f.play(in.data(), out.data(), 480) == BUFFER_VALID);
  CHECK(out == want);
}

TEST_CASE("object: a format that the effect cannot take plays unchanged, off, and in the log") {
  for (const auto& [rate, channels, why] :
       {std::tuple{48000u, 16u, "16 channels"}, std::tuple{384000u, 2u, "384000"}}) {
    fixture f;
    REQUIRE(f.initialize() == S_OK);
    CHECK(f.shown() == std::tuple(true, true, true));
    CHECK(!f.logged(why));
    CHECK(f.lock(rate, channels) == S_OK);
    CHECK(f.logged(why));
    CHECK(f.shown() == std::tuple(false, false, false));
    const auto in = noise(std::size_t{480} * channels);
    std::vector<float> out(in.size());
    CHECK(f.play(in.data(), out.data(), 480) == BUFFER_VALID);
    CHECK(out == in);
    CHECK(f.play(in.data(), out.data(), 480, BUFFER_SILENT) == BUFFER_SILENT);
    CHECK(out == std::vector<float>(in.size()));
    f.store(fx::windows::strength_key, 0.5); // a change meanwhile is kept
    f.tell();
    CHECK(f.unlock() == S_OK);
    CHECK(f.shown() == std::tuple(true, true, true));
    REQUIRE(f.lock() == S_OK);
    const auto sound = noise(960);
    CHECK(apart(settled(f, sound), settled({}, 0.5, sound)) < 1e-5F);
  }
}

TEST_CASE("object: what is stored holds from the first sample, and a change is heard") {
  fixture f;
  f.store(fx::windows::first_knob_key, -6.0);
  f.store(fx::windows::first_knob_key + 1, false);
  REQUIRE(f.initialize() == S_OK);
  REQUIRE(f.lock() == S_OK);
  const auto in = noise(960);
  auto got = in, want = in;
  auto chain = chain_of({.louder = -6, .thin = false});
  chain.process(want);
  f.play(got.data(), got.data(), 480);
  CHECK(got == want);
  f.store(fx::windows::first_knob_key, 3.0);
  f.store(fx::windows::strength_key, 0.25);
  // Nobody has told it yet, and what it is told of others does not count.
  f.tell(GUID{});
  f.tell(id, APO_NOTIFICATION_TYPE_ENDPOINT_VOLUME);
  f.tell(id, APO_NOTIFICATION_TYPE_SYSTEM_EFFECTS_PROPERTY_CHANGE,
         AUDIO_SYSTEMEFFECTS_PROPERTYSTORE_TYPE_VOLATILE); // where its own mark is
  f.face<IAudioProcessingObjectNotifications>()->HandleNotification(nullptr);
  CHECK(apart(settled(f, in), settled({.louder = -6, .thin = false}, 1, in)) < 1e-5F);
  f.tell();
  CHECK(apart(settled(f, in), settled({.louder = 3, .thin = false}, 0.25, in)) < 1e-4F);
  CHECK_EQ(f.device.store.open.load(), 0);
}

TEST_CASE("object: stored values of another type, or that no knob can have, do no harm") {
  fixture f;
  f.store(fx::windows::first_knob_key, true);    // a switch for a number
  f.store(fx::windows::first_knob_key + 1, 0.0); // a number for a switch
  f.store(fx::windows::on_key, 0.0);
  f.store(fx::windows::strength_key, std::numeric_limits<double>::quiet_NaN());
  REQUIRE(f.initialize() == S_OK);
  REQUIRE(f.lock() == S_OK);
  const auto in = noise(960);
  auto got = in, want = in;
  auto chain = chain_of({});
  chain.process(want);
  f.play(got.data(), got.data(), 480);
  CHECK(got == want);
  f.store(fx::windows::first_knob_key, -6.0);
  f.store(fx::windows::strength_key, 0.5);
  f.tell();
  CHECK(apart(settled(f, in), settled({.louder = -6}, 0.5, in)) < 1e-4F);
  f.store(fx::windows::first_knob_key, 1e300);
  f.store(fx::windows::strength_key, 17.0);
  f.tell();
  CHECK(apart(settled(f, in), settled({}, 1, in)) < 1e-4F);
}

TEST_CASE("object: a store that cannot be read leaves the settings as they are") {
  fixture f;
  REQUIRE(f.initialize() == S_OK);
  REQUIRE(f.lock() == S_OK);
  const auto in = noise(960);
  const auto before = settled({}, 1, in);
  const std::size_t lines = f.log.lines().size(); // of memory that Windows did not lock, or none
  for (int what = 0; what < 4; ++what) {
    f.device.store.closed = what == 0;
    f.device.store.unreadable = what == 1   ? fx::windows::on_key
                                : what == 2 ? fx::windows::strength_key
                                : what == 3 ? fx::windows::first_knob_key + 1
                                            : 0;
    f.store(fx::windows::first_knob_key, -3.0);
    f.tell();
    CHECK_EQ(f.log.lines().size(), lines + static_cast<std::size_t>(what) + 1);
    CHECK(apart(settled(f, in), before) < 1e-5F);
    CHECK_EQ(f.device.store.open.load(), 0);
  }
  CHECK(f.logged("cannot be used (0x80004005)"));
  f.device.store.unreadable = 0;
  f.tell();
  CHECK(apart(settled(f, in), settled({.louder = -3}, 1, in)) < 1e-4F);
}

TEST_CASE("object: it leaves a mark when sound begins to go through it, and only then") {
  const auto now = [] {
    FILETIME time{};
    GetSystemTimeAsFileTime(&time);
    return std::uint64_t{time.dwHighDateTime} << 32 | time.dwLowDateTime;
  };
  fixture f;
  const auto mark = [&f] { return fx::windows::read_mark(f.device.store, id); };
  REQUIRE(f.initialize() == S_OK);
  CHECK_EQ(mark(), 0u);
  REQUIRE(f.lock(48000, 16) == S_OK); // which it passes unchanged
  CHECK_EQ(mark(), 0u);
  REQUIRE(f.unlock() == S_OK);
  const std::uint64_t before = now();
  REQUIRE(f.lock() == S_OK);
  CHECK(mark() >= before);
  CHECK(mark() <= now());
  CHECK(f.device.store.value({id, fx::windows::on_key}).vt == VT_EMPTY); // no setting
  REQUIRE(f.unlock() == S_OK);
  f.device.store.read_only = true;
  CHECK(f.lock() == S_OK); // it plays without one
  CHECK(f.logged("it cannot leave its mark"));
}

TEST_CASE("object: Windows' switch goes to the store, and on again is as strong as before") {
  fixture f;
  f.device.store.changed = [&](const PROPERTYKEY&, auto) { f.tell(); };
  f.store(fx::windows::strength_key, 0.5);
  REQUIRE(f.initialize() == S_OK);
  REQUIRE(f.lock() == S_OK);
  const auto effects = f.face<IAudioSystemEffects3>();
  const auto in = noise(960);
  CHECK(effects->SetAudioSystemEffectState(GUID{}, AUDIO_SYSTEMEFFECT_STATE_OFF) == E_INVALIDARG);
  CHECK(effects->SetAudioSystemEffectState(id, AUDIO_SYSTEMEFFECT_STATE_OFF) == S_OK);
  CHECK(f.shown() == std::tuple(false, false, true));
  const PROPVARIANT off = f.device.store.value({id, fx::windows::on_key});
  CHECK(off.vt == VT_BOOL);
  CHECK(off.boolVal == VARIANT_FALSE);
  CHECK(apart(settled(f, in), settled({}, 0, in)) == 0.0F);
  CHECK(effects->SetAudioSystemEffectState(id, AUDIO_SYSTEMEFFECT_STATE_ON) == S_OK);
  CHECK(f.device.store.value({id, fx::windows::on_key}).boolVal == VARIANT_TRUE);
  CHECK(f.shown() == std::tuple(true, true, true));
  CHECK(apart(settled(f, in), settled({}, 0.5, in)) < 1e-5F);
}

TEST_CASE("object: a switch that cannot be stored changes nothing, and says so") {
  fixture f;
  REQUIRE(f.initialize() == S_OK);
  REQUIRE(f.lock() == S_OK);
  const auto effects = f.face<IAudioSystemEffects3>();
  f.device.store.read_only = true;
  CHECK(effects->SetAudioSystemEffectState(id, AUDIO_SYSTEMEFFECT_STATE_OFF) == E_ACCESSDENIED);
  f.device.store.read_only = false;
  f.device.store.unwritable = fx::windows::on_key;
  CHECK(effects->SetAudioSystemEffectState(id, AUDIO_SYSTEMEFFECT_STATE_OFF) == STG_E_ACCESSDENIED);
  f.device.store.unwritable = 0;
  f.device.store.full = true;
  CHECK(effects->SetAudioSystemEffectState(id, AUDIO_SYSTEMEFFECT_STATE_OFF) == E_FAIL);
  CHECK(f.shown() == std::tuple(true, true, true));
  const auto in = noise(960);
  CHECK(apart(settled(f, in), settled({}, 1, in)) == 0.0F);
  CHECK_EQ(f.device.store.open.load(), 0);
}

// An event of the engine, which closes its handle when it likes.
struct engine_event {
  engine_event() {
    REQUIRE(DuplicateHandle(GetCurrentProcess(), theirs, GetCurrentProcess(), &mine, 0, FALSE,
                            DUPLICATE_SAME_ACCESS));
  }
  ~engine_event() { CloseHandle(mine); }
  engine_event(const engine_event&) = delete;
  bool told() const { return WaitForSingleObject(mine, 0) == WAIT_OBJECT_0; }
  HANDLE theirs = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  HANDLE mine = nullptr;
};

TEST_CASE("object: an event of Windows' is signaled when what it shows changes") {
  fixture f;
  REQUIRE(f.initialize() == S_OK);
  const auto effects = f.face<IAudioSystemEffects3>();
  const engine_event listed, states;
  (void)f.shown(listed.theirs, states.theirs);
  (void)f.shown(); // asking without an event leaves the first ones
  CloseHandle(listed.theirs);
  CloseHandle(states.theirs);
  const auto told = [&] {
    const bool one = listed.told(), other = states.told();
    CHECK_EQ(one, other);
    return one;
  };
  CHECK(!told());
  f.store(fx::windows::first_knob_key, 1.0);
  f.tell();
  CHECK(!told()); // a knob is not what it shows
  // Off, off again, and on.
  for (const bool changes : {true, false, true}) {
    const auto to = f.shown() == std::tuple(true, true, true) || !changes
                        ? AUDIO_SYSTEMEFFECT_STATE_OFF
                        : AUDIO_SYSTEMEFFECT_STATE_ON;
    CHECK(effects->SetAudioSystemEffectState(id, to) == S_OK);
    CHECK_EQ(told(), changes);
  }
  CHECK(f.lock(48000, 16) == S_OK);
  CHECK(told());
  CHECK(f.unlock() == S_OK);
  CHECK(told());
}

TEST_CASE("object: the lists need a place for the answer, and an event that is one") {
  fixture f;
  REQUIRE(f.initialize() == S_OK);
  const auto effects = f.face<IAudioSystemEffects3>();
  GUID* ids = nullptr;
  AUDIO_SYSTEMEFFECT* all = nullptr;
  UINT count = 0;
  CHECK(effects->GetEffectsList(nullptr, &count, nullptr) == E_POINTER);
  CHECK(effects->GetEffectsList(&ids, nullptr, nullptr) == E_POINTER);
  CHECK(effects->GetControllableSystemEffectsList(nullptr, &count, nullptr) == E_POINTER);
  CHECK(effects->GetControllableSystemEffectsList(&all, nullptr, nullptr) == E_POINTER);
  // A handle that is none is refused, with nothing to free.
  HANDLE none = reinterpret_cast<HANDLE>(std::uintptr_t{0x7ffffff0});
  CHECK(FAILED(effects->GetEffectsList(&ids, &count, none)));
  CHECK(ids == nullptr);
  CHECK_EQ(count, 0u);
  CHECK(FAILED(effects->GetControllableSystemEffectsList(&all, &count, none)));
  CHECK(all == nullptr);
}

TEST_CASE("object: it asks to be told of its own store on its own output") {
  fixture f;
  REQUIRE(f.initialize() == S_OK);
  const auto notifications = f.face<IAudioProcessingObjectNotifications>();
  APO_NOTIFICATION_DESCRIPTOR* wanted = nullptr;
  DWORD count = 0;
  CHECK(notifications->GetApoNotificationRegistrationInfo(nullptr, &count) == E_POINTER);
  CHECK(notifications->GetApoNotificationRegistrationInfo(&wanted, nullptr) == E_POINTER);
  const ULONG before = f.device.count;
  REQUIRE(notifications->GetApoNotificationRegistrationInfo(&wanted, &count) == S_OK);
  REQUIRE(count == 1);
  CHECK(wanted->type == APO_NOTIFICATION_TYPE_SYSTEM_EFFECTS_PROPERTY_CHANGE);
  CHECK(wanted->audioSystemEffectsPropertyChange.device == &f.device);
  CHECK(wanted->audioSystemEffectsPropertyChange.propertyStoreContext == id);
  CHECK_EQ(f.device.count.load(), before + 1); // the caller's
  wanted->audioSystemEffectsPropertyChange.device->Release();
  CoTaskMemFree(wanted);
}

TEST_CASE("object: an effect that throws passes the sound, and one that is turned plays on") {
  const auto in = noise(960);
  {
    fixture f;
    f.store(fx::windows::first_knob_key, -12.0); // there it throws
    REQUIRE(f.initialize() == S_OK);
    CHECK(f.lock() == S_OK);
    CHECK(f.logged("the effect threw"));
    CHECK(f.shown() == std::tuple(false, false, false));
    auto out = in;
    CHECK(f.play(out.data(), out.data(), 480) == BUFFER_VALID);
    CHECK(out == in);
    CHECK(f.play(in.data(), out.data(), 480, BUFFER_SILENT) == BUFFER_SILENT);
    CHECK(out == std::vector<float>(960));
    HNSTIME time = 7;
    CHECK(f.face<IAudioProcessingObject>()->GetLatency(&time) == S_OK);
    CHECK_EQ(time, 0);
    CHECK(f.unlock() == S_OK);
  }
  // A knob where the effect throws, and one where the chain refuses it.
  for (const auto& [where, why] :
       {std::pair{-12.0, "the effect threw"}, std::pair{11.0, "limiter"}}) {
    fixture f;
    REQUIRE(f.initialize() == S_OK);
    REQUIRE(f.lock() == S_OK);
    f.store(fx::windows::first_knob_key, where);
    f.tell();
    CHECK(f.logged(why));
    CHECK(apart(settled(f, in), settled({}, 1, in)) == 0.0F);
    // What is beside the bad knob counts all the same.
    f.store(fx::windows::strength_key, 0.5);
    f.tell();
    CHECK(apart(settled(f, in), settled({}, 0.5, in)) < 1e-5F);
    f.store(fx::windows::on_key, false);
    f.tell();
    CHECK(f.shown() == std::tuple(false, false, true));
    CHECK(apart(settled(f, in), settled({}, 0, in)) == 0.0F);
  }
}

TEST_CASE("object: everything is given back, in whatever order it goes") {
  for (const bool locked : {true, false})
    for (const bool inner_first : {true, false}) {
      fixture f;
      REQUIRE(f.initialize() == S_OK);
      if (locked)
        REQUIRE(f.lock() == S_OK);
      auto apo = f.face<IAudioProcessingObject>();
      auto rt = f.face<IAudioProcessingObjectRT>();
      CHECK(f.device.count > 1);
      if (inner_first)
        apo = {};
      rt = {};
      apo = {};
      CHECK_EQ(f.object.count.load(), 1u);
      f.object.inner = {};
      CHECK(DllCanUnloadNow() == S_OK);
      CHECK_EQ(f.device.count.load(), 1u);
      CHECK_EQ(f.device.store.count.load(), 1u);
      CHECK_EQ(f.log.count.load(), 1u);
      CHECK_EQ(f.services.count.load(), 1u);
      CHECK_EQ(f.devices.count.load(), 1u);
    }
}

TEST_CASE("object: knobs turn on another thread, also while a format is locked and unlocked") {
  fixture f;
  f.watched = false; // the other thread calls Windows, as it may
  REQUIRE(f.initialize() == S_OK);
  std::atomic<bool> done{false};
  std::thread hand([&] {
    const auto notifications = f.face<IAudioProcessingObjectNotifications>();
    const auto effects = f.face<IAudioSystemEffects3>();
    for (int i = 0; i < 3000; ++i) {
      f.store(fx::windows::first_knob_key, i % 12 - 6.0);
      f.tell();
      if (i % 5 == 0)
        effects->SetAudioSystemEffectState(id, i % 2 == 0 ? AUDIO_SYSTEMEFFECT_STATE_ON
                                                          : AUDIO_SYSTEMEFFECT_STATE_OFF);
    }
    done = true;
  });
  const auto in = noise(960, 0.8F);
  float most = 0;
  unsigned wrong = 0;
  for (unsigned round = 0; !done || round < 3; ++round) {
    wrong += f.lock() != S_OK;
    for (int i = 0; i < 20; ++i) {
      auto block = in;
      f.play(block.data(), block.data(), 480);
      for (const float x : block)
        most = std::fmax(most, std::fabs(x));
    }
    wrong += f.unlock() != S_OK;
  }
  hand.join();
  CHECK_EQ(wrong, 0u);
  CHECK(most > 0.1F);
  CHECK(most <= 1.0F);
}

TEST_CASE("object: a format that it offered keeps the DLL, also when the effect is gone") {
  IAudioMediaType* offered = nullptr;
  {
    fixture f;
    media_type whole(48000, 2, false);
    REQUIRE(f.face<IAudioProcessingObject>()->IsInputFormatSupported(nullptr, &whole, &offered) ==
            S_FALSE);
    f.object.inner = {};
  }
  CHECK(DllCanUnloadNow() == S_FALSE);
  CHECK_EQ(offered->GetAudioFormat()->nChannels, 2);
  CHECK_EQ(offered->Release(), 0u);
  CHECK(DllCanUnloadNow() == S_OK);
}

namespace {
// How many pages there are in the region of `at`, and how many of them Windows holds in memory.
std::pair<std::size_t, std::size_t> pages_at(const void* at) {
  MEMORY_BASIC_INFORMATION region{};
  REQUIRE(VirtualQuery(at, &region, sizeof region) != 0);
  std::pair<std::size_t, std::size_t> made{0, 0};
  for (std::size_t offset = 0; offset < region.RegionSize; offset += 4096) {
    PSAPI_WORKING_SET_EX_INFORMATION page{};
    page.VirtualAddress = static_cast<char*>(region.BaseAddress) + offset;
    REQUIRE(K32QueryWorkingSetEx(GetCurrentProcess(), &page, sizeof(page)) != 0);
    ++made.first;
    made.second += page.VirtualAttributes.Locked;
  }
  return made;
}
} // namespace

TEST_CASE("object: what the audio call reads is locked in memory, the object and the chain") {
  fixture f;
  REQUIRE(f.initialize() == S_OK);
  const auto rt = f.face<IAudioProcessingObjectRT>();
  for (int again = 0; again < 2; ++again) {
    CHECK_EQ(pages_at(rt.get()).second, 0u);
    REQUIRE(f.lock() == S_OK);
    std::vector<float> block(960);
    f.play(block.data(), block.data(), 480);
    const auto object = pages_at(rt.get()), chain = pages_at(here::last);
    CHECK_EQ(object.first, 1u);
    CHECK_EQ(object.second, 1u);
    CHECK(chain.first >= sizeof(chain_of({})) / 4096);
    CHECK_EQ(chain.second, chain.first);
    CHECK(!f.logged("paged out"));
    CHECK(f.unlock() == S_OK);
  }
  CHECK_EQ(pages_at(rt.get()).second, 0u);
  // Also when the sound only passes.
  REQUIRE(f.lock(48000, 16) == S_OK);
  CHECK_EQ(pages_at(rt.get()).second, 1u);
}

namespace {
// Sets the hook of the fakes for as long as it lives.
struct at_each_call {
  explicit at_each_call(std::function<void(const char*)> what) {
    fake::when_called = std::move(what);
  }
  ~at_each_call() { fake::when_called = nullptr; }
  at_each_call(const at_each_call&) = delete;
};
// Whether a call on another thread, which takes the object's lock and calls nobody, comes back.
// The thread goes to `others`, to be joined when nothing is in its way any more.
bool answers(IAudioProcessingObject* apo, std::vector<std::thread>& others) {
  std::promise<void> done;
  const auto through = done.get_future();
  others.emplace_back([apo, done = std::move(done)]() mutable {
    HNSTIME time = 0;
    (void)apo->GetLatency(&time);
    done.set_value();
  });
  return through.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
}
} // namespace

TEST_CASE("object: whatever it calls of the engine's, another call of it need not wait") {
  fixture f;
  std::vector<std::string> called, waited;
  std::vector<std::thread> others;
  {
    const at_each_call hook([&, apo = f.face<IAudioProcessingObject>().get()](const char* method) {
      called.emplace_back(method);
      if (waited.empty() && !answers(apo, others))
        waited.emplace_back(method);
    });
    CHECK(f.initialize() == S_OK);
    CHECK(f.lock() == S_OK);
    f.store(fx::windows::first_knob_key, 11.0); // which it cannot have, and logs
    f.tell();
    CHECK(f.unlock() == S_OK);
    f.store(fx::windows::first_knob_key, -12.0); // there it throws
    CHECK(f.lock() == S_OK);
    CHECK(f.unlock() == S_OK);
    CHECK(f.lock(48000, 16) == S_OK);
    CHECK(f.unlock() == S_OK);
    CHECK(f.face<IAudioSystemEffects3>()->SetAudioSystemEffectState(
              id, AUDIO_SYSTEMEFFECT_STATE_OFF) == S_OK);
    (void)f.shown();
    f.device.store.closed = true;
    f.tell();
    f.device.store.closed = false;
    f.registers();
  }
  for (auto& each : others)
    each.join();
  CHECK_EQ(waited.size(), 0u);
  for (const char* method :
       {"QueryService", "Item", "Activate", "OpenUserPropertyStore", "GetValue", "SetValue",
        "Commit", "ApoLog", "GetAudioFormat", "AddRef"})
    CHECK(std::ranges::find(called, method) != called.end());
}

TEST_CASE("object: of two reads of the store that overlap, the one that began last counts") {
  fixture f;
  REQUIRE(f.initialize() == S_OK);
  int reads = 0;
  {
    // After the first read has seen "on", a program stores "off", and all of that is read
    // before the first read goes on.
    const at_each_call hook([&](const char* method) {
      if (std::string_view(method) == "GetValue" && ++reads == 2) {
        f.store(fx::windows::on_key, false);
        f.tell();
      }
    });
    f.tell();
  }
  CHECK(reads >= 2);
  CHECK(f.shown() == std::tuple(false, false, true));
}

TEST_CASE("object: a program that stores while Windows' switch does has the last word") {
  fixture f;
  REQUIRE(f.initialize() == S_OK);
  bool once = false;
  f.device.store.changed = [&](const PROPERTYKEY&, auto) { // within the switch's own commit
    if (!std::exchange(once, true))
      f.store(fx::windows::on_key, true);
    f.tell();
  };
  CHECK(f.face<IAudioSystemEffects3>()->SetAudioSystemEffectState(
            id, AUDIO_SYSTEMEFFECT_STATE_OFF) == S_OK);
  f.device.store.changed = nullptr;
  CHECK(once);
  CHECK(f.device.store.value({id, fx::windows::on_key}).boolVal == VARIANT_TRUE);
  CHECK(f.shown() == std::tuple(true, true, true));
}

TEST_CASE("object: what is stored before the registration, or before the lock, is what plays") {
  const auto in = noise(960);
  for (const bool registers : {true, false}) {
    fixture f;
    REQUIRE(f.initialize() == S_OK);
    f.store(fx::windows::on_key, false); // and nobody tells of it
    if (registers) {
      f.registers();
      CHECK(f.shown() == std::tuple(false, false, true));
    } else {
      REQUIRE(f.lock() == S_OK);
      CHECK(f.shown() == std::tuple(false, false, true));
      auto got = in;
      got.resize(2 * (480 + late));
      f.play(got.data(), got.data(), 480 + late);
      // The sound as it came, later by the limiter's delay.
      CHECK(std::equal(in.begin(), in.end(), got.begin() + 2 * late));
    }
  }
}

TEST_CASE("object: a knob that one rate cannot have plays at the next rate, as in a new object") {
  const auto in = noise(2 * 960);
  const auto first_block = [&](fixture& f) {
    REQUIRE(f.lock(96000) == S_OK);
    auto out = in;
    f.play(out.data(), out.data(), 960);
    return out;
  };
  fixture lived, fresh;
  REQUIRE(lived.initialize() == S_OK);
  REQUIRE(lived.lock(48000) == S_OK);
  lived.store(fx::windows::first_knob_key + 2, 30000.0);
  lived.tell();
  CHECK(lived.logged("30000"));
  CHECK(apart(settled(lived, in), settled({}, 1, in)) == 0.0F);
  CHECK(lived.unlock() == S_OK);
  lived.device.store.closed = true; // it still knows what was stored
  const auto got = first_block(lived);
  fresh.store(fx::windows::first_knob_key + 2, 30000.0);
  REQUIRE(fresh.initialize() == S_OK);
  CHECK(got == first_block(fresh));
}

TEST_CASE("object: more frames than were agreed are neither read, written nor reported") {
  for (const unsigned channels : {2u, 16u}) {
    fixture f;
    REQUIRE(f.initialize() == S_OK);
    media_type type(48000, channels);
    REQUIRE(f.lock(type, type, 480, 500) == S_OK);
    const auto in = noise(std::size_t{960} * channels);
    std::vector<float> out(in.size(), 9.0F);
    for (const auto flags : {BUFFER_VALID, BUFFER_SILENT}) {
      APO_CONNECTION_PROPERTY a{reinterpret_cast<UINT_PTR>(in.data()), 960, flags,
                                APO_CONNECTION_PROPERTY_SIGNATURE};
      APO_CONNECTION_PROPERTY b{reinterpret_cast<UINT_PTR>(out.data()), 0, BUFFER_INVALID,
                                APO_CONNECTION_PROPERTY_SIGNATURE};
      f.audio_call(a, b);
      CHECK_EQ(b.u32ValidFrameCount, 480u);
      const auto agreed = out.begin() + std::ptrdiff_t{480} * channels;
      CHECK(std::all_of(agreed, out.end(), [](float x) { return x == 9.0F; }));
      CHECK(std::none_of(out.begin(), agreed, [](float x) { return x == 9.0F; }));
    }
  }
}

TEST_CASE("object: a switch that Windows shows as fixed is refused, and so is a third state") {
  fixture f;
  REQUIRE(f.initialize() == S_OK);
  const auto effects = f.face<IAudioSystemEffects3>();
  CHECK(effects->SetAudioSystemEffectState(id, static_cast<AUDIO_SYSTEMEFFECT_STATE>(2)) ==
        E_INVALIDARG);
  REQUIRE(f.lock(48000, 16) == S_OK);
  CHECK(!std::get<2>(f.shown()));
  for (const auto state : {AUDIO_SYSTEMEFFECT_STATE_ON, AUDIO_SYSTEMEFFECT_STATE_OFF})
    CHECK(effects->SetAudioSystemEffectState(id, state) == HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
  CHECK(f.device.store.value({id, fx::windows::on_key}).vt == VT_EMPTY);
  CHECK(f.unlock() == S_OK);
  CHECK(f.shown() == std::tuple(true, true, true));
}

TEST_CASE("object: Reset leaves what plays as it is, with its tail") {
  fixture f, steady;
  for (fixture* each : {&f, &steady}) {
    REQUIRE(each->initialize() == S_OK);
    REQUIRE(each->lock() == S_OK);
  }
  for (int i = 0; i < 3; ++i) {
    auto a = noise(960), b = a;
    f.play(a.data(), a.data(), 480);
    steady.play(b.data(), b.data(), 480);
    CHECK(a == b);
    CHECK(f.face<IAudioProcessingObject>()->Reset() == S_OK);
  }
}

TEST_CASE("object: its memory is what the README says") {
  CHECK(sizeof(fx::windows::effect_object) <= 512);
  CHECK(fx::host::the_effect.align <= 4096);
}
