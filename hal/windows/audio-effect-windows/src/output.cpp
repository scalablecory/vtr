// The outputs of this computer, and the installed effects; contracts in
// vtr/audio_effect/output.hpp and devices.hpp.
#include "devices.hpp"

#include <algorithm>
#include <cfgmgr32.h>
#include <string>
#include <vtr/audio_effect/settings.hpp>

namespace vtr::audio_effect {
namespace windows {
namespace {
// The SDK only declares both, for a program that defines them itself.
constexpr PROPERTYKEY friendly_name{
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
constexpr PROPERTYKEY device_format{
    {0xf19f064d, 0x082c, 0x4e27, {0xbc, 0x73, 0x68, 0x82, 0xa1, 0xbb, 0x8e, 0x4c}}, 0};

void check(HRESULT got) {
  if (got == E_OUTOFMEMORY)
    throw std::bad_alloc(); // NOLINT: what the standard library throws for it
  if (FAILED(got))
    raise<io_failure>(output_error::untold);
}

} // namespace

std::string utf8(const wchar_t* text) {
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  std::string made(static_cast<std::size_t>(std::max(bytes, 1)), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, -1, made.data(), bytes, nullptr, nullptr);
  made.pop_back(); // the zero at its end
  return made;
}
std::wstring wide(const std::string& text) {
  const int units = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
  std::wstring made(static_cast<std::size_t>(std::max(units, 1)), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, made.data(), units);
  made.pop_back();
  return made;
}

namespace {
// A value of a store, given back when it goes. VT_EMPTY when it cannot be read.
class value {
public:
  value(IPropertyStore& from, const PROPERTYKEY& key) noexcept {
    PropVariantInit(&is);
    if (FAILED(from.GetValue(key, &is)))
      PropVariantInit(&is);
  }
  ~value() { PropVariantClear(&is); }
  value(const value&) = delete;
  PROPVARIANT is;
};

// Empty when the device is gone.
std::string id_of(IMMDevice& device) {
  LPWSTR text = nullptr;
  if (FAILED(device.GetId(&text)))
    return {};
  const struct given_back {
    LPWSTR text;
    ~given_back() { CoTaskMemFree(text); }
  } back{text};
  return utf8(text);
}

output read(IMMDevice& device) {
  output made{.id = id_of(device), .name = {}};
  reference<IPropertyStore> about;
  if (made.id.empty() || FAILED(device.OpenPropertyStore(STGM_READ, about.out())))
    return {};
  if (const value name(*about, friendly_name); name.is.vt == VT_LPWSTR)
    made.name = utf8(name.is.pwszVal);
  if (const value format(*about, device_format); format.is.vt == VT_BLOB)
    if (const auto told = read_wave_format(
            {reinterpret_cast<const std::byte*>(format.is.blob.pBlobData), format.is.blob.cbSize}))
      made.format = *told;
  return made;
}

} // namespace

reference<IMMDeviceEnumerator> devices() {
  // COM for threads that did not set it up. It stays for the rest of the program: a store that a
  // program holds needs it.
  static CO_MTA_USAGE_COOKIE cookie;
  static const HRESULT ready = CoIncrementMTAUsage(&cookie);
  check(ready);
  reference<IMMDeviceEnumerator> made;
  check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                         __uuidof(IMMDeviceEnumerator), made.any()));
  return made;
}

std::vector<output> read_outputs(IMMDeviceEnumerator& from) {
  std::string first;
  reference<IMMDevice> chosen;
  if (SUCCEEDED(from.GetDefaultAudioEndpoint(eRender, eConsole, chosen.out())))
    first = id_of(*chosen); // without one there may still be others
  reference<IMMDeviceCollection> all;
  check(from.EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, all.out()));
  UINT count = 0;
  check(all->GetCount(&count));
  std::vector<output> made;
  for (UINT i = 0; i < count; ++i) {
    reference<IMMDevice> device;
    if (FAILED(all->Item(i, device.out())))
      continue;
    output one = read(*device);
    if (one.id.empty())
      continue;
    one.is_default = one.id == first;
    made.insert(one.is_default ? made.begin() : made.end(), std::move(one));
  }
  return made;
}

namespace {
HRESULT store_at(IMMDevice& device, const GUID& id, IAudioSystemEffectsPropertyStore** out) {
  PROPVARIANT whose;
  PropVariantInit(&whose);
  whose.vt = VT_CLSID;
  GUID mine = id;
  whose.puuid = &mine; // ours: it is not to be cleared
  return device.Activate(__uuidof(IAudioSystemEffectsPropertyStore), CLSCTX_INPROC_SERVER, &whose,
                         reinterpret_cast<void**>(out));
}
} // namespace

IAudioSystemEffectsPropertyStore* open_store(IMMDeviceEnumerator& from,
                                             const std::string& output_id, const GUID& id) {
  reference<IMMDevice> device;
  if (const HRESULT got = from.GetDevice(wide(output_id).c_str(), device.out()); FAILED(got)) {
    if (got == E_OUTOFMEMORY)
      throw std::bad_alloc(); // NOLINT: what the standard library throws for it
    raise<state_conflict>(output_error::gone);
  }
  IAudioSystemEffectsPropertyStore* store = nullptr;
  const HRESULT got = store_at(*device, id, &store);
  if (got == E_OUTOFMEMORY)
    throw std::bad_alloc(); // NOLINT: what the standard library throws for it
  if (got == E_ACCESSDENIED)
    raise<state_conflict>(settings_error::no_right);
  if (got == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) // the keys of an installation are not there
    raise<state_conflict>(settings_error::elsewhere);
  if (FAILED(got))
    raise<io_failure>(settings_error::store);
  return store;
}

void forget_settings(IMMDeviceEnumerator& from, const GUID& id) {
  reference<IMMDeviceCollection> all;
  check(from.EnumAudioEndpoints(eRender, DEVICE_STATEMASK_ALL, all.out()));
  UINT count = 0;
  check(all->GetCount(&count));
  for (UINT i = 0; i < count; ++i) {
    reference<IMMDevice> device;
    reference<IAudioSystemEffectsPropertyStore> store;
    if (SUCCEEDED(all->Item(i, device.out())) && SUCCEEDED(store_at(*device, id, store.out())))
      (void)store->ResetUserPropertyStore();
  }
}

bool lists_effect(HKEY root, const GUID& id) noexcept {
  wchar_t path[] = L"AudioEngine\\AudioProcessingObjects\\{00000000-0000-0000-0000-000000000000}";
  constexpr int id_units = 39; // of a UUID in braces, with the zero at its end
  StringFromGUID2(id, path + std::size(path) - id_units, id_units);
  registry_key found;
  return RegOpenKeyExW(root, path, 0, KEY_READ, found.out()) == ERROR_SUCCESS;
}

std::vector<registry_key> effect_lists() {
  constexpr const wchar_t* effects = L"{5989fce8-9cd0-467d-8a6a-5419e31529d4}"; // the class
  constexpr ULONG which = CM_GETIDLIST_FILTER_CLASS | CM_GETIDLIST_FILTER_PRESENT;
  std::vector<wchar_t> ids; // each with a zero at its end, and one more behind the last
  CONFIGRET got = CR_BUFFER_SMALL;
  // One may be installed between the two calls, but not again and again.
  for (int tries = 0; tries < 4 && got == CR_BUFFER_SMALL; ++tries) {
    ULONG units = 0;
    if (CM_Get_Device_ID_List_SizeW(&units, effects, which) != CR_SUCCESS)
      raise<io_failure>(output_error::untold);
    ids.assign(units + 1, L'\0');
    got = CM_Get_Device_ID_ListW(effects, ids.data(), units, which);
  }
  if (got != CR_SUCCESS)
    raise<io_failure>(output_error::untold);
  std::vector<registry_key> made;
  for (wchar_t* id = ids.data(); *id != 0; id += wcslen(id) + 1) {
    DEVINST component = 0;
    registry_key its;
    if (CM_Locate_DevNodeW(&component, id, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS &&
        CM_Open_DevNode_Key(component, KEY_READ, 0, RegDisposition_OpenExisting, its.out(),
                            CM_REGISTRY_SOFTWARE) == CR_SUCCESS)
      made.push_back(std::move(its));
  }
  registry_key classes;
  if (RegOpenKeyExW(HKEY_CLASSES_ROOT, nullptr, 0, KEY_READ, classes.out()) == ERROR_SUCCESS)
    made.push_back(std::move(classes));
  return made;
}
} // namespace windows

std::vector<output> outputs() { return windows::read_outputs(*windows::devices()); }

output default_output() {
  auto all = outputs();
  if (all.empty() || !all.front().is_default)
    raise<state_conflict>(output_error::none);
  return std::move(all.front());
}

namespace detail {
bool installed(const std::array<std::uint8_t, 16>& id) {
  return std::ranges::any_of(windows::effect_lists(), [&](const windows::registry_key& list) {
    return windows::lists_effect(list.get(), windows::guid_of(id));
  });
}

namespace {
IAudioSystemEffectsPropertyStore& store_of(const output& of,
                                           const std::array<std::uint8_t, 16>& id) {
  // Then nothing is asked of the output: whether Windows makes a store for an effect that it
  // does not know is not documented.
  if (!installed(id))
    raise<state_conflict>(output_error::not_installed);
  return *windows::open_store(*windows::devices(), of.id, windows::guid_of(id));
}
} // namespace
stored_settings::stored_settings(const output& of, const std::array<std::uint8_t, 16>& id,
                                 std::span<const host::dial> dials)
    : store_(store_of(of, id)), id_(id), dials_(dials) {}
} // namespace detail
} // namespace vtr::audio_effect
