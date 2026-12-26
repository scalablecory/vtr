// An installation's packages in Windows' store of drivers, and what they leave in the keys of
// the sound cards. Contract in this_computer.hpp.
#include "audio_service.hpp"
#include "this_computer.hpp"

#include <algorithm>
#include <cfgmgr32.h>
#include <iterator>
#include <newdev.h>
#include <setupapi.h>

namespace vtr::audio_effect::windows {
namespace {
using std::wstring;
constexpr GUID audio_interfaces{// KSCATEGORY_AUDIO
                                0x6994ad04,
                                0x93ef,
                                0x11d0,
                                {0xa3, 0xcc, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96}};
constexpr DEVPROPKEY instance_id{
    // DEVPKEY_Device_InstanceId
    {0x78c34fc8, 0x104a, 0x4aca, {0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57}},
    256};
constexpr DEVPROPKEY hardware_ids{
    // DEVPKEY_Device_HardwareIds
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}},
    3};

// A set of devices of SetupAPI, given back when it goes.
struct device_set {
  explicit device_set(HDEVINFO of) : is(of) {}
  ~device_set() {
    if (is != INVALID_HANDLE_VALUE)
      SetupDiDestroyDeviceInfoList(is);
  }
  device_set(const device_set&) = delete;
  HDEVINFO is;
};

// The device that an interface belongs to; empty if there is none.
wstring device_of(const wstring& card) {
  wchar_t id[MAX_DEVICE_ID_LEN]{};
  ULONG size = sizeof id;
  DEVPROPTYPE type = 0;
  if (CM_Get_Device_Interface_PropertyW(card.c_str(), &instance_id, &type,
                                        reinterpret_cast<PBYTE>(id), &size, 0) != CR_SUCCESS ||
      type != DEVPROP_TYPE_STRING)
    return {};
  return id;
}
std::vector<std::string> models_of(const wstring& device) {
  DEVINST at = 0;
  wstring id = device;
  wchar_t text[2048]{};
  ULONG size = sizeof text - 2 * sizeof(wchar_t); // so that it ends, whatever is written
  DEVPROPTYPE type = 0;
  std::vector<std::string> made;
  if (CM_Locate_DevNodeW(&at, id.data(), CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS &&
      CM_Get_DevNode_PropertyW(at, &hardware_ids, &type, reinterpret_cast<PBYTE>(text), &size, 0) ==
          CR_SUCCESS &&
      type == DEVPROP_TYPE_STRING_LIST)
    for (const wchar_t* each = text; *each != 0; each += wcslen(each) + 1)
      made.push_back(utf8(each));
  return made;
}

// The key FX of an interface, below which its effects are named. Without a handle if there is
// none.
registry_key effects_of(const wstring& card, REGSAM access) {
  registry_key its, fx;
  if (CM_Open_Device_Interface_KeyW(card.c_str(), access, RegDisposition_OpenExisting, its.out(),
                                    0) == CR_SUCCESS)
    (void)RegOpenKeyExW(its.get(), L"FX", 0, access, fx.out());
  return fx;
}

std::vector<std::string> keys_below(HKEY of) {
  std::vector<std::string> made;
  wchar_t name[256]; // no name of a key is longer
  for (DWORD i = 0;; ++i) {
    DWORD units = std::size(name);
    if (RegEnumKeyExW(of, i, name, &units, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
      return made;
    made.push_back(utf8(name));
  }
}
effect_key read_key(HKEY fx, const std::string& number) {
  effect_key made{.number = number, .values = {}, .keys = {}};
  registry_key key;
  if (RegOpenKeyExW(fx, wide(number).c_str(), 0, KEY_READ, key.out()) != ERROR_SUCCESS)
    return made;
  made.keys = keys_below(key.get());
  wchar_t name[1024];
  std::vector<std::byte> bytes(64 * 1024); // an effect's values are some hundred bytes
  for (DWORD i = 0;; ++i) {
    DWORD units = std::size(name), size = static_cast<DWORD>(bytes.size()), type = 0;
    const LSTATUS got = RegEnumValueW(key.get(), i, name, &units, nullptr, &type,
                                      reinterpret_cast<BYTE*>(bytes.data()), &size);
    if (got == ERROR_NO_MORE_ITEMS)
      return made;
    // One that cannot be read is kept as what no effect's value is.
    if (got != ERROR_SUCCESS)
      size = 0;
    made.values[utf8(name)] = {.type = type, .bytes = {bytes.begin(), bytes.begin() + size}};
  }
}

// Every interface that a sound card has or had.
std::vector<wstring> all_cards() {
  GUID which = audio_interfaces;
  std::vector<wchar_t> paths;
  CONFIGRET got = CR_BUFFER_SMALL;
  // One may come between the two calls, but not again and again.
  for (int tries = 0; tries < 4 && got == CR_BUFFER_SMALL; ++tries) {
    ULONG units = 0;
    got = CM_Get_Device_Interface_List_SizeW(&units, &which, nullptr,
                                             CM_GET_DEVICE_INTERFACE_LIST_ALL_DEVICES);
    if (got != CR_SUCCESS)
      break;
    paths.assign(units + 1, L'\0');
    got = CM_Get_Device_Interface_ListW(&which, nullptr, paths.data(), units,
                                        CM_GET_DEVICE_INTERFACE_LIST_ALL_DEVICES);
  }
  if (got != CR_SUCCESS)
    raise<io_failure>(install_error::windows);
  std::vector<wstring> made;
  for (const wchar_t* path = paths.data(); *path != 0; path += wcslen(path) + 1)
    made.emplace_back(path);
  return made;
}

// Each package's INF file in Windows' folder that had the name `original` before.
std::vector<wstring> published(const std::string& original) {
  const wstring system = system_folder();
  const wstring folder = system.substr(0, system.rfind(L'\\')) + L"\\INF\\";
  std::vector<wstring> made;
  WIN32_FIND_DATAW file{};
  const HANDLE find = FindFirstFileW((folder + L"oem*.inf").c_str(), &file);
  if (find == INVALID_HANDLE_VALUE)
    return made;
  do {
    const wstring path = folder + file.cFileName;
    DWORD size = 0;
    if (SetupGetInfInformationW(path.c_str(), INFINFO_INF_NAME_IS_ABSOLUTE, nullptr, 0, &size) == 0)
      continue;
    std::vector<std::uint64_t> room(size / sizeof(std::uint64_t) + 1);
    auto* const about = reinterpret_cast<PSP_INF_INFORMATION>(room.data());
    SP_ORIGINAL_FILE_INFO_W was{};
    was.cbSize = sizeof was;
    if (SetupGetInfInformationW(path.c_str(), INFINFO_INF_NAME_IS_ABSOLUTE, about, size, &size) !=
            0 &&
        SetupQueryInfOriginalFileInformationW(about, 0, nullptr, &was) != 0 &&
        same_name(utf8(was.OriginalInfName), original))
      made.push_back(path);
  } while (FindNextFileW(find, &file) != 0);
  FindClose(find);
  return made;
}
} // namespace

card_place read_place(const std::string& card) {
  const wstring path = wide(card);
  card_place made;
  made.hardware = model_of(models_of(device_of(path)));
  made.reference = card.substr(card.rfind('\\') + 1);
  if (made.hardware.empty())
    raise<state_conflict>(install_error::other_card);
  const registry_key fx = effects_of(path, KEY_READ);
  if (fx.get() != nullptr)
    for (const std::string& number : keys_below(fx.get()))
      made.keys.push_back(read_key(fx.get(), number));
  if (made.keys.empty())
    made.keys.push_back({.number = "0", .values = {}, .keys = {}});
  return made;
}

bool this_computer::has_packages() {
  return !published(names_.card_inf).empty() || !published(names_.component_inf).empty();
}

void this_computer::add_effect() {
  const wstring folder = install_folder() + L"\\package";
  const wstring path = folder + L"\\" + wide(names_.component_inf);
  need(SetupCopyOEMInfW(path.c_str(), folder.c_str(), SPOST_PATH, 0, nullptr, 0, nullptr,
                        nullptr) != 0);
}
void this_computer::add_card() {
  FILETIME now{};
  GetSystemTimeAsFileTime(&now);
  since_ = std::uint64_t{now.dwHighDateTime} << 32 | now.dwLowDateTime;
  const wstring path = install_folder() + L"\\package\\" + wide(names_.card_inf);
  BOOL restart = FALSE;
  audio_paused quiet;
  need(DiInstallDriverW(nullptr, path.c_str(), 0, &restart) != 0);
  restart_ = restart_ || restart != FALSE;
  need_none(static_cast<LSTATUS>(quiet.resume()));
}

void this_computer::remove_package(const std::string& inf) {
  std::uint32_t code = 0;
  for (const wstring& path : published(inf)) {
    BOOL restart = FALSE;
    if (DiUninstallDriverW(nullptr, path.c_str(), 0, &restart) == 0)
      code = GetLastError();
    restart_ = restart_ || restart != FALSE;
  }
  if (code != 0)
    fail(code);
}
void this_computer::remove_card() {
  if (published(names_.card_inf).empty())
    return; // nothing sounds different, so no sound stops
  audio_paused quiet;
  remove_package(names_.card_inf);
  need_none(static_cast<LSTATUS>(quiet.resume()));
}
void this_computer::remove_effect() {
  remove_components(); // before their driver, which is in use while they are there
  remove_package(names_.component_inf);
}

void this_computer::remove_components() {
  // Windows names the component by the extension that asked for it, and a number.
  const std::string ours = "SWD\\DRIVERENUM\\" + names_.extension + "#";
  const device_set all(SetupDiGetClassDevsW(nullptr, L"SWD", nullptr, DIGCF_ALLCLASSES));
  need(all.is != INVALID_HANDLE_VALUE);
  std::uint32_t code = 0;
  SP_DEVINFO_DATA one{};
  one.cbSize = sizeof one;
  for (DWORD i = 0; SetupDiEnumDeviceInfo(all.is, i, &one) != 0; ++i) {
    wchar_t id[MAX_DEVICE_ID_LEN]{};
    if (SetupDiGetDeviceInstanceIdW(all.is, &one, id, std::size(id), nullptr) == 0 ||
        !same_name(utf8(id).substr(0, ours.size()), ours))
      continue;
    BOOL restart = FALSE;
    if (DiUninstallDevice(nullptr, all.is, &one, 0, &restart) == 0)
      code = GetLastError();
    restart_ = restart_ || restart != FALSE;
  }
  if (code != 0)
    fail(code);
}

bool this_computer::clean_keys(HKEY fx) {
  bool found = false;
  for (const std::string& number : keys_below(fx)) {
    const effect_key was = read_key(fx, number);
    const undoing back = to_take_out(was, names_.id);
    const wstring path = wide(number);
    if (back.whole_key) {
      need_none(RegDeleteTreeW(fx, path.c_str()));
      found = true;
      continue;
    }
    registry_key key;
    need_none(RegOpenKeyExW(fx, path.c_str(), 0, KEY_ALL_ACCESS, key.out()));
    for (const auto& [name, value] : back.values) {
      need_none(value ? RegSetValueExW(key.get(), wide(name).c_str(), 0, value->type,
                                       reinterpret_cast<const BYTE*>(value->bytes.data()),
                                       static_cast<DWORD>(value->bytes.size()))
                      : RegDeleteValueW(key.get(), wide(name).c_str()));
      found = true;
    }
    for (const std::string& below : was.keys)
      if (same_name(below, names_.id)) {
        need_none(RegDeleteTreeW(key.get(), wide(below).c_str()));
        found = true;
      }
  }
  return found;
}

void this_computer::clean_cards() {
  std::vector<wstring> changed;
  for (const wstring& card : all_cards()) {
    const registry_key fx = effects_of(card, KEY_READ);
    if (fx.get() == nullptr)
      continue;
    const auto numbers = keys_below(fx.get());
    const bool has = std::ranges::any_of(numbers, [&](const std::string& number) {
      const effect_key key = read_key(fx.get(), number);
      const undoing back = to_take_out(key, names_.id);
      return back.whole_key || !back.values.empty() ||
             std::ranges::any_of(key.keys, [&](const auto& k) { return same_name(k, names_.id); });
    });
    if (!has)
      continue; // of the others nothing is opened for writing
    const registry_key ours = effects_of(card, KEY_ALL_ACCESS);
    if (ours.get() == nullptr)
      fail(ERROR_ACCESS_DENIED);
    (void)clean_keys(ours.get());
    // The key FX itself was made with the first one below it. It is not deleted while it has any.
    registry_key its;
    if (CM_Open_Device_Interface_KeyW(card.c_str(), KEY_ALL_ACCESS, RegDisposition_OpenExisting,
                                      its.out(), 0) == CR_SUCCESS &&
        keys_below(ours.get()).empty())
      (void)RegDeleteKeyExW(its.get(), L"FX", 0, 0);
    const wstring device = device_of(card);
    if (!device.empty() && std::ranges::find(changed, device) == changed.end())
      changed.push_back(device);
  }
  if (changed.empty())
    return;
  audio_paused quiet;
  for (const wstring& device : changed)
    restart(device);
  need_none(static_cast<LSTATUS>(quiet.resume()));
}

void this_computer::restart(const wstring& device) {
  DEVINST at = 0;
  wstring id = device;
  if (CM_Locate_DevNodeW(&at, id.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
    return; // it is not there, and begins with the clean keys when it comes
  const device_set one(SetupDiCreateDeviceInfoList(nullptr, nullptr));
  need(one.is != INVALID_HANDLE_VALUE);
  SP_DEVINFO_DATA its{};
  its.cbSize = sizeof its;
  need(SetupDiOpenDeviceInfoW(one.is, device.c_str(), nullptr, 0, &its) != 0);
  SP_PROPCHANGE_PARAMS how{};
  how.ClassInstallHeader = {.cbSize = sizeof(SP_CLASSINSTALL_HEADER),
                            .InstallFunction = DIF_PROPERTYCHANGE};
  how.StateChange = DICS_PROPCHANGE;
  how.Scope = DICS_FLAG_CONFIGSPECIFIC;
  need(SetupDiSetClassInstallParamsW(one.is, &its, &how.ClassInstallHeader, sizeof how) != 0);
  need(SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, one.is, &its) != 0);
  SP_DEVINSTALL_PARAMS_W after{};
  after.cbSize = sizeof after;
  if (SetupDiGetDeviceInstallParamsW(one.is, &its, &after) != 0)
    restart_ = restart_ || (after.Flags & (DI_NEEDREBOOT | DI_NEEDRESTART)) != 0;
}
} // namespace vtr::audio_effect::windows
