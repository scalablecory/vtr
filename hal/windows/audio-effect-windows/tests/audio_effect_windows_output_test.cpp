// The list of outputs and the installed effects (vtr/audio_effect/output.hpp), read from
// devices of the test, and once from this computer: nothing of what it has is printed.
#include "../examples/night.hpp"
#include <vtr/audio_effect/output.hpp>
#include <vtr/audio_effect/settings.hpp>
#include <vtr/testing/testing.hpp>
// Behind vtr's, as it includes windows.h:
#include "../src/devices.hpp"
#include "../src/testing_fakes.hpp"
// Above, the order counts.
#include <algorithm>
#include <deque>
#include <string>
#include <vector>

namespace {
namespace fx = vtr::audio_effect;
using fx::output_error;
using fx::settings_error;
const GUID night_id = fx::windows::guid_of(fx::host::id_of<night>());

LPWSTR text_of(const std::wstring& text) {
  const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
  void* const made = CoTaskMemAlloc(bytes);
  std::memcpy(made, text.c_str(), bytes);
  return static_cast<LPWSTR>(made);
}

// What an output says of itself. It is read-only, as each device's is for a program.
struct properties final : fx::testing::counted<IPropertyStore> {
  std::wstring name;
  std::vector<std::byte> format;
  int nothing = 0; // reads that found nothing
  STDMETHODIMP GetCount(DWORD*) override { return E_NOTIMPL; }
  STDMETHODIMP GetAt(DWORD, PROPERTYKEY*) override { return E_NOTIMPL; }
  STDMETHODIMP SetValue(REFPROPERTYKEY, REFPROPVARIANT) override { return STG_E_ACCESSDENIED; }
  STDMETHODIMP Commit() override { return E_NOTIMPL; }
  STDMETHODIMP GetValue(REFPROPERTYKEY key, PROPVARIANT* out) override {
    PropVariantInit(out);
    if (key.pid == 14 && !name.empty()) {
      out->vt = VT_LPWSTR;
      out->pwszVal = text_of(name);
    } else if (key.pid == 0 && !format.empty()) {
      out->vt = VT_BLOB;
      out->blob.cbSize = static_cast<ULONG>(format.size());
      out->blob.pBlobData = static_cast<BYTE*>(CoTaskMemAlloc(format.size()));
      std::memcpy(out->blob.pBlobData, format.data(), format.size());
    } else {
      ++nothing;
    }
    return S_OK;
  }
};
struct device final : fx::testing::counted<IMMDevice> {
  explicit device(std::wstring its_id, std::wstring its_name) : id(std::move(its_id)) {
    about.name = std::move(its_name);
  }
  std::wstring id;
  properties about;
  fx::testing::fake_store store;
  bool gone = false;
  HRESULT answer = S_OK; // to a program that wants the store
  int asked = 0;         // for the store
  STDMETHODIMP Activate(REFIID iid, DWORD, PROPVARIANT* how, void** out) override {
    *out = nullptr;
    ++asked;
    if (iid != __uuidof(IAudioSystemEffectsPropertyStore) || how == nullptr ||
        how->vt != VT_CLSID || *how->puuid != night_id)
      return E_INVALIDARG;
    return FAILED(answer) ? answer : store.QueryInterface(iid, out);
  }
  STDMETHODIMP OpenPropertyStore(DWORD access, IPropertyStore** out) override {
    *out = nullptr;
    if (access != STGM_READ)
      return E_ACCESSDENIED;
    return about.QueryInterface(__uuidof(IPropertyStore), reinterpret_cast<void**>(out));
  }
  STDMETHODIMP GetId(LPWSTR* out) override {
    *out = gone ? nullptr : text_of(id);
    return gone ? AUDCLNT_E_DEVICE_INVALIDATED : S_OK;
  }
  STDMETHODIMP GetState(DWORD*) override { return E_NOTIMPL; }
  static constexpr HRESULT AUDCLNT_E_DEVICE_INVALIDATED = static_cast<HRESULT>(0x88890004);
};
struct computer final : fx::testing::counted<IMMDeviceEnumerator>, IMMDeviceCollection {
  std::deque<device> all;
  int chosen = -1; // the default one, if there is one
  HRESULT answer = S_OK;
  DWORD wanted = DEVICE_STATE_ACTIVE; // the outputs that are to be asked for

  STDMETHODIMP QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
  STDMETHODIMP_(ULONG) AddRef() override { return ++count; }
  STDMETHODIMP_(ULONG) Release() override { return --count; }
  STDMETHODIMP EnumAudioEndpoints(EDataFlow flow, DWORD states,
                                  IMMDeviceCollection** out) override {
    CHECK_EQ(flow, eRender);
    CHECK_EQ(states, wanted);
    *out = nullptr;
    if (FAILED(answer))
      return answer;
    ++count;
    *out = this;
    return S_OK;
  }
  STDMETHODIMP GetDefaultAudioEndpoint(EDataFlow, ERole, IMMDevice** out) override {
    return chosen < 0 ? give(nullptr, out) : give(&all[static_cast<std::size_t>(chosen)], out);
  }
  STDMETHODIMP GetDevice(LPCWSTR id, IMMDevice** out) override {
    const auto at = std::ranges::find(all, id, &device::id);
    return give(at == all.end() ? nullptr : &*at, out);
  }
  STDMETHODIMP RegisterEndpointNotificationCallback(IMMNotificationClient*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP UnregisterEndpointNotificationCallback(IMMNotificationClient*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP GetCount(UINT* out) override {
    *out = static_cast<UINT>(all.size());
    return S_OK;
  }
  STDMETHODIMP Item(UINT place, IMMDevice** out) override { return give(&all[place], out); }

  // Whether everything that was handed out came back.
  bool whole() const {
    return count == 1 && std::ranges::all_of(all, [](const device& each) {
             return each.count == 1 && each.about.count == 1 && each.store.count == 1;
           });
  }

private:
  static HRESULT give(device* from, IMMDevice** out) {
    *out = from;
    if (from == nullptr)
      return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    from->AddRef();
    return S_OK;
  }
};

enum class kind { nothing, state_conflict, io_failure };
template <class Call>
kind thrown(auto why, Call call) {
  Call* volatile hidden = &call; // or the compiler may drop the handlers
  try {
    (*hidden)();
  } catch (const vtr::state_conflict& e) {
    CHECK(e.is(why));
    return kind::state_conflict;
  } catch (const vtr::io_failure& e) {
    CHECK(e.is(why));
    return kind::io_failure;
  }
  return kind::nothing;
}
} // namespace

TEST_CASE("output: the default one is first, and each has its name, id and format") {
  computer here;
  here.all.emplace_back(L"{a}", L"Kopfh\u00f6rer");
  here.all.emplace_back(L"{b}", L"Speakers (Card)");
  here.all.emplace_back(L"{c}", L"Screen");
  here.chosen = 1;
  const auto six = fx::float32_format({.rate = 48000, .channels = 6});
  here.all[1].about.format.assign(six.begin(), six.end());
  {
    const auto all = fx::windows::read_outputs(here);
    REQUIRE(all.size() == 3u);
    CHECK(all[0].name == "Speakers (Card)" && all[0].id == "{b}" && all[0].is_default);
    CHECK_EQ(all[0].format.channels, 6);
    CHECK_EQ(all[0].format.rate, 48000u);
    CHECK(all[1].name == "Kopfh\xc3\xb6rer" && all[1].id == "{a}" && !all[1].is_default);
    CHECK_EQ(all[1].format.rate, 0u);
    CHECK(all[2].name == "Screen" && !all[2].is_default);
  }
  CHECK(here.whole());
}

TEST_CASE("output: one that goes away is left out, and one without a name or format is not") {
  computer here;
  here.all.emplace_back(L"{a}", L"Gone");
  here.all.emplace_back(L"{b}", L"");
  here.all[0].gone = true;
  here.all[1].about.format.assign(7, std::byte{1}); // too short to say anything
  here.chosen = 0;
  const auto all = fx::windows::read_outputs(here);
  REQUIRE(all.size() == 1u);
  CHECK(all[0].id == "{b}" && all[0].name.empty() && !all[0].is_default);
  CHECK_EQ(all[0].format.rate, 0u);
  CHECK(here.whole());
}

TEST_CASE("output: a computer without outputs has none, and one that does not answer throws") {
  computer here;
  CHECK(fx::windows::read_outputs(here).empty());
  here.answer = E_FAIL;
  CHECK(thrown(output_error::untold, [&] { (void)fx::windows::read_outputs(here); }) ==
        kind::io_failure);
  here.answer = E_OUTOFMEMORY;
  bool no_memory = false;
  try {
    (void)fx::windows::read_outputs(here);
  } catch (const std::bad_alloc&) {
    no_memory = true;
  }
  CHECK(no_memory);
  CHECK(here.whole());
}

TEST_CASE("output: the store of the effect is that of the output with the id") {
  computer here;
  here.all.emplace_back(L"{a}", L"One");
  here.all.emplace_back(L"{b}", L"Two");
  auto* const store = fx::windows::open_store(here, "{b}", night_id);
  CHECK(store == &here.all[1].store);
  CHECK_EQ(here.all[0].asked, 0);
  CHECK_EQ(here.all[1].store.count, 2u); // ours to give back
  store->Release();
  CHECK(here.whole());
}

TEST_CASE("output: the settings are forgotten on every output, whatever one of them refuses") {
  computer here;
  here.wanted = DEVICE_STATEMASK_ALL;
  for (const wchar_t* id : {L"{a}", L"{b}", L"{c}", L"{d}"}) {
    here.all.emplace_back(id, L"One");
    fx::settings<night>(here.all.back().store).save({.hold = 3});
  }
  here.all[0].answer = HRESULT_FROM_WIN32(ERROR_NOT_FOUND); // the effect is not on it
  here.all[1].store.read_only = true;
  fx::windows::forget_settings(here, night_id);
  std::vector<double> holds;
  for (auto& each : here.all)
    holds.push_back(fx::settings<night>(each.store).load().hold);
  CHECK(holds == std::vector<double>{3, 3, 12, 12});
  CHECK(here.whole());
  here.answer = E_FAIL;
  CHECK(thrown(output_error::untold, [&] { fx::windows::forget_settings(here, night_id); }) ==
        kind::io_failure);
}

TEST_CASE("output: what may go wrong with the store is told apart") {
  computer here;
  here.all.emplace_back(L"{a}", L"One");
  const auto open = [&](const char* id) {
    return [&here, id] { (void)fx::windows::open_store(here, id, night_id); };
  };
  CHECK(thrown(output_error::gone, open("{b}")) == kind::state_conflict);
  here.all[0].answer = E_ACCESSDENIED;
  CHECK(thrown(settings_error::no_right, open("{a}")) == kind::state_conflict);
  here.all[0].answer = HRESULT_FROM_WIN32(ERROR_NOT_FOUND); // as seen where it is not installed
  CHECK(thrown(settings_error::elsewhere, open("{a}")) == kind::state_conflict);
  here.all[0].answer = E_NOINTERFACE; // Windows 10
  CHECK(thrown(settings_error::store, open("{a}")) == kind::io_failure);
  CHECK(here.whole());
}

namespace {
// This computer's outputs, also those that are not connected now.
struct every_state final : fx::testing::counted<IMMDeviceEnumerator> {
  explicit every_state(IMMDeviceEnumerator& of) : real(of) {}
  IMMDeviceEnumerator& real;
  STDMETHODIMP EnumAudioEndpoints(EDataFlow flow, DWORD, IMMDeviceCollection** out) override {
    return real.EnumAudioEndpoints(flow, DEVICE_STATEMASK_ALL, out);
  }
  STDMETHODIMP GetDefaultAudioEndpoint(EDataFlow flow, ERole role, IMMDevice** out) override {
    return real.GetDefaultAudioEndpoint(flow, role, out);
  }
  STDMETHODIMP GetDevice(LPCWSTR, IMMDevice**) override { return E_NOTIMPL; }
  STDMETHODIMP RegisterEndpointNotificationCallback(IMMNotificationClient*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP UnregisterEndpointNotificationCallback(IMMNotificationClient*) override {
    return E_NOTIMPL;
  }
};
} // namespace

TEST_CASE("output: Windows' own entries are read, with names and formats") {
  (void)fx::outputs(); // which readies COM
  fx::windows::reference<IMMDeviceEnumerator> real;
  REQUIRE(SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                     __uuidof(IMMDeviceEnumerator), real.any())));
  every_state here(*real);
  const auto all = fx::windows::read_outputs(here);
  if (all.empty())
    SKIP("this computer never had an output");
  CHECK(std::ranges::any_of(all, [](const fx::output& each) { return !each.name.empty(); }));
  CHECK(std::ranges::any_of(all, [](const fx::output& each) {
    return each.format.rate >= 8000 && each.format.channels >= 1;
  }));
}

TEST_CASE("output: this computer's list can be read, and night is not installed on it") {
  const auto all = fx::outputs();
  std::size_t defaults = 0;
  for (std::size_t i = 0; i < all.size(); ++i) {
    CHECK(!all[i].id.empty());
    defaults += all[i].is_default;
    CHECK(!all[i].is_default || i == 0);
  }
  CHECK(defaults <= 1);
  CHECK(!fx::installed<night>());
  if (defaults == 0) {
    CHECK(thrown(output_error::none, [] { (void)fx::default_output(); }) == kind::state_conflict);
    return;
  }
  const auto first = fx::default_output();
  CHECK(first.id == all[0].id);
}

// The output does not exist, so that no mistake here can open the settings of a real one.
TEST_CASE("output: an effect that is not installed is refused before the output is looked for") {
  const fx::output nowhere{.id = "no such output", .name = {}};
  CHECK(thrown(output_error::not_installed, [&] { const fx::settings<night> knobs(nowhere); }) ==
        kind::state_conflict);
}

TEST_CASE("output: an effect that is installed is found where Windows lists it") {
  const auto lists = fx::windows::effect_lists();
  REQUIRE(!lists.empty()); // the classes of the computer, at the least
  std::size_t found = 0;
  for (const auto& list : lists) {
    HKEY effects = nullptr;
    if (RegOpenKeyExW(list.get(), L"AudioEngine\\AudioProcessingObjects", 0, KEY_READ, &effects) !=
        ERROR_SUCCESS)
      continue;
    wchar_t name[64];
    DWORD units = 64;
    GUID id{};
    if (RegEnumKeyExW(effects, 0, name, &units, nullptr, nullptr, nullptr, nullptr) ==
            ERROR_SUCCESS &&
        SUCCEEDED(CLSIDFromString(name, &id))) {
      ++found;
      CHECK(fx::windows::lists_effect(list.get(), id));
      std::array<std::uint8_t, 16> bytes{};
      const auto whole = [&](unsigned long part, std::size_t at, int count) {
        for (int i = 0; i < count; ++i)
          bytes[at + static_cast<std::size_t>(i)] =
              static_cast<std::uint8_t>(part >> (8 * (count - 1 - i)));
      };
      whole(id.Data1, 0, 4);
      whole(id.Data2, 4, 2);
      whole(id.Data3, 6, 2);
      std::ranges::copy(id.Data4, bytes.begin() + 8);
      CHECK(fx::detail::installed(bytes));
      ++id.Data1; // another effect's
      CHECK(!fx::windows::lists_effect(list.get(), id));
    }
    RegCloseKey(effects);
  }
  if (found == 0)
    SKIP("this Windows lists no audio effect");
}
