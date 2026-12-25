// An installation's files and its keys in the registry: the program below Program Files, its
// entry under "Installed apps", and the journal. Contract in this_computer.hpp.
#include "this_computer.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <knownfolders.h>
#include <shlobj_core.h>

namespace vtr::audio_effect::windows {
namespace {
using std::wstring;
constexpr REGSAM all_64 = KEY_ALL_ACCESS | KEY_WOW64_64KEY;

// An open file, closed when it goes.
struct file {
  explicit file(HANDLE of) : is(of) {}
  ~file() {
    if (is != INVALID_HANDLE_VALUE)
      CloseHandle(is);
  }
  file(const file&) = delete;
  HANDLE is;
};

std::span<const std::byte> bytes_of(std::string_view text) {
  return std::as_bytes(std::span(text));
}

LSTATUS set_text(HKEY key, const wchar_t* name, const wstring& text) {
  return RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(text.c_str()),
                        static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t)));
}
LSTATUS set_number(HKEY key, const wchar_t* name, DWORD number) {
  return RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&number),
                        sizeof number);
}
LSTATUS made_or_open(const wstring& path, registry_key& key) {
  return RegCreateKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, nullptr, 0, all_64, nullptr,
                         key.out(), nullptr);
}
// Success also when there is none.
LSTATUS erase_key(const wstring& path) {
  const LSTATUS got = RegDeleteTreeW(HKEY_LOCAL_MACHINE, path.c_str());
  return got == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : got;
}

wstring this_program() {
  wstring path(MAX_PATH, L'\0');
  for (;;) {
    const DWORD units = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (units < path.size()) {
      path.resize(units);
      return path;
    }
    path.resize(path.size() * 2);
  }
}
} // namespace

wstring program_files() {
  wchar_t* path = nullptr;
  const HRESULT got = SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &path);
  const wstring made = SUCCEEDED(got) ? path : L"";
  CoTaskMemFree(path);
  if (made.empty())
    raise<io_failure>(install_error::windows);
  return made;
}
wstring system_folder() {
  wchar_t path[MAX_PATH];
  const UINT units = GetSystemDirectoryW(path, MAX_PATH);
  if (units == 0 || units >= MAX_PATH)
    raise<io_failure>(install_error::windows);
  return path;
}

void this_computer::fail(std::uint32_t code) {
  if (code_ == 0)
    code_ = code;
  raise<io_failure>(install_error::windows);
}

wstring this_computer::folder() const { return program_files() + L"\\" + wide(names_.folder); }
wstring this_computer::install_folder() const { return folder() + L"\\install"; }
wstring this_computer::journal_key() const { return L"SOFTWARE\\vtr\\" + wide(names_.folder); }
wstring this_computer::list_key() const {
  return L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\vtr " + wide(names_.folder);
}

// The journal is one value, so that it is there as a whole or not at all: "whole" or "begun",
// the volume in millionths, "muted" or "loud", and the card.
std::optional<journal> this_computer::read_journal() {
  registry_key key;
  const LSTATUS opened = RegOpenKeyExW(HKEY_LOCAL_MACHINE, journal_key().c_str(), 0,
                                       KEY_READ | KEY_WOW64_64KEY, key.out());
  if (opened == ERROR_FILE_NOT_FOUND)
    return std::nullopt;
  need_none(opened);
  wchar_t text[1024];
  DWORD size = sizeof text;
  journal made;
  // One that says nothing is of an installation that was cut off before it changed anything
  // else, or was changed by hand: then the removal does without its volume.
  if (RegGetValueW(key.get(), nullptr, L"State", RRF_RT_REG_SZ, nullptr, text, &size) !=
      ERROR_SUCCESS)
    return made;
  wchar_t state[8], sound[8];
  unsigned level = 0;
  int read = 0;
  if (swscanf_s(text, L"%7ls %u %7ls %n", state, static_cast<unsigned>(std::size(state)), &level,
                sound, static_cast<unsigned>(std::size(sound)), &read) != 3)
    return made;
  made.whole = std::wstring_view(state) == L"whole";
  made.was = {.level = static_cast<float>(std::min(level, 1'000'000U)) / 1e6F,
              .muted = std::wstring_view(sound) == L"muted"};
  made.card = utf8(text + read);
  return made;
}
void this_computer::write_journal(const journal& what) {
  registry_key key;
  need_none(made_or_open(journal_key(), key));
  const auto level = static_cast<unsigned>(what.was.level * 1e6F + 0.5F);
  need_none(set_text(key.get(), L"State",
                     (what.whole ? L"whole " : L"begun ") + std::to_wstring(level) +
                         (what.was.muted ? L" muted " : L" loud ") + wide(what.card)));
  need_none(RegFlushKey(key.get())); // before anything else is done, also if the power goes
}
void this_computer::erase_journal() {
  need_none(erase_key(journal_key()));
  // The maker's key goes with its last effect. It is not deleted while it has keys below it.
  (void)RegDeleteKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\vtr", KEY_WOW64_64KEY, 0);
}

void this_computer::write_file(const wstring& path, std::span<const std::byte> bytes) {
  const file made(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr));
  need(made.is != INVALID_HANDLE_VALUE);
  DWORD written = 0;
  need(WriteFile(made.is, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) != 0 &&
       written == bytes.size());
}

void this_computer::copy_program() {
  const wstring package = install_folder() + L"\\package";
  for (const wstring& each : {folder(), install_folder(), package})
    need(CreateDirectoryW(each.c_str(), nullptr) != 0 || GetLastError() == ERROR_ALREADY_EXISTS);
  const wstring from = this_program();
  const wstring to = folder() + L"\\" + wide(names_.folder) + L".exe";
  if (CompareStringOrdinal(from.c_str(), -1, to.c_str(), -1, TRUE) != CSTR_EQUAL) {
    // Its bytes alone: a mark that the file came from the internet stays behind.
    const file own(CreateFileW(from.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, 0, nullptr));
    need(own.is != INVALID_HANDLE_VALUE);
    LARGE_INTEGER size{};
    need(GetFileSizeEx(own.is, &size) != 0);
    std::vector<std::byte> bytes(static_cast<std::size_t>(size.QuadPart));
    DWORD read = 0;
    need(ReadFile(own.is, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) != 0 &&
         read == bytes.size());
    write_file(to, bytes);
  }
  SYSTEMTIME today;
  GetLocalTime(&today);
  char date[16];
  std::snprintf(date, sizeof date, "%02d/%02d/%04d", today.wMonth, today.wDay, today.wYear);
  // Signed as they are, and never read from beside the program that installs.
  write_file(package + L"\\" + wide(names_.dll), dll_);
  write_file(package + L"\\" + wide(names_.component_inf),
             bytes_of(component_text(names_, version_, date)));
  write_file(package + L"\\" + wide(names_.card_inf),
             bytes_of(card_text(names_, version_, date, place_)));
  write_file(install_folder() + L"\\sign.ps1", bytes_of(signing_script));
}

void this_computer::erase_package_files() {
  if (folder_is_anothers())
    return;
  std::error_code failed;
  std::filesystem::remove_all(install_folder(), failed);
  if (failed)
    fail(static_cast<std::uint32_t>(failed.value())); // NOLINT(value-call)
}

bool this_computer::folder_is_anothers() const {
  for (const wstring& ours : {journal_key(), list_key()}) {
    registry_key key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ours.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, key.out()) ==
        ERROR_SUCCESS)
      return false;
  }
  std::error_code none;
  // An empty one may be what a removal left until the next start.
  return std::filesystem::exists(folder(), none) && !std::filesystem::is_empty(folder(), none);
}

void this_computer::erase_program() {
  if (folder_is_anothers())
    return;
  const wstring program = folder() + L"\\" + wide(names_.folder) + L".exe";
  (void)SetCurrentDirectoryW(system_folder().c_str()); // a folder that is in use stays
  if (DeleteFileW(program.c_str()) == 0 && GetLastError() != ERROR_FILE_NOT_FOUND &&
      GetLastError() != ERROR_PATH_NOT_FOUND) {
    // It is this one, or another that runs: Windows deletes it when it starts next. Under
    // another name, so that an installation before that keeps its own.
    const wstring gone = folder() + L"-removed-" + std::to_wstring(GetTickCount64()) + L".exe";
    need(MoveFileExW(program.c_str(), gone.c_str(), 0) != 0);
    need(MoveFileExW(gone.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT) != 0);
  }
  std::error_code failed;
  std::filesystem::remove_all(folder(), failed);
  // Somebody's command line stands in it: it is empty, and goes at the next start.
  if (failed && MoveFileExW(folder().c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT) == 0)
    fail(static_cast<std::uint32_t>(failed.value())); // NOLINT(value-call)
}

void this_computer::list_program() {
  registry_key key;
  need_none(made_or_open(list_key(), key));
  const wstring program = folder() + L"\\" + wide(names_.folder) + L".exe";
  need_none(set_text(key.get(), L"DisplayName", wide(names_.title)));
  need_none(set_text(key.get(), L"DisplayVersion", wide(version_)));
  need_none(set_text(key.get(), L"Publisher", wide(names_.maker)));
  need_none(set_text(key.get(), L"InstallLocation", folder()));
  need_none(set_text(key.get(), L"UninstallString", L"\"" + program + L"\" remove"));
  need_none(set_number(key.get(), L"NoModify", 1));
  need_none(set_number(key.get(), L"NoRepair", 1));
}
void this_computer::unlist_program() { need_none(erase_key(list_key())); }
} // namespace vtr::audio_effect::windows
