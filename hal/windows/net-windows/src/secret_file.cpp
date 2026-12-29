// The file that a system_network keeps a secret in: secrets' calls, with this network's errors, and
// what a person types when others can open it. In a file of its own, so that a program that keeps
// none links nothing of it.
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/secrets/system.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <sddl.h>

namespace vtr::net {

namespace {

// The path as Windows takes it; empty when it is no UTF-8, which is the name of no file here.
std::wstring wide(std::string_view path) {
  const int size = static_cast<int>(path.size());
  std::wstring out(path.size(), L'\0'); // never more than the bytes
  out.resize(static_cast<std::size_t>(
      ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), size, out.data(), size)));
  return out;
}
// The same back. A name that is no text gets a sign in the place of what is none.
std::string narrow(std::wstring_view text) {
  const int size = static_cast<int>(text.size());
  std::string out(text.size() * 3, '\0'); // never more than that
  out.resize(static_cast<std::size_t>(::WideCharToMultiByte(
      CP_UTF8, 0, text.data(), size, out.data(), static_cast<int>(out.size()), nullptr, nullptr)));
  return out;
}

// From its disk on, so that a line with it can be typed in any folder.
std::wstring whole(const std::wstring& path) {
  std::wstring out(::GetFullPathNameW(path.c_str(), 0, nullptr, nullptr), L'\0');
  out.resize(::GetFullPathNameW(path.c_str(), static_cast<DWORD>(out.size()), out.data(), nullptr));
  return out.empty() ? path : out;
}

// The person who runs this program, as icacls takes them: "PC\Ada Lovelace", or the number that
// Windows has for them where it does not tell the name. Empty when it tells neither.
std::wstring this_person() {
  HANDLE token = nullptr;
  if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token) == 0)
    return {};
  alignas(TOKEN_USER) std::byte room[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
  DWORD size = 0;
  const bool known = ::GetTokenInformation(token, TokenUser, room, sizeof room, &size) != 0;
  (void)::CloseHandle(token);
  if (!known)
    return {};
  const PSID number = reinterpret_cast<const TOKEN_USER*>(room)->User.Sid;
  wchar_t name[256], domain[256];
  DWORD name_size = 256, domain_size = 256;
  SID_NAME_USE kind{};
  if (::LookupAccountSidW(nullptr, number, name, &name_size, domain, &domain_size, &kind) != 0)
    return std::wstring(domain, domain_size) + L"\\" + std::wstring(name, name_size);
  LPWSTR text = nullptr;
  if (::ConvertSidToStringSidW(number, &text) == 0)
    return {};
  const std::wstring out = std::wstring(L"*") + text;
  (void)::LocalFree(text);
  return out;
}

std::string mend_of(std::string_view path, secrets::error because) {
  if (because == secrets::error::no_rights_here)
    return "This disk gives everybody every right: keep the file on another one.";
  if (because == secrets::error::somebody_elses)
    return "It belongs to another user of this computer: keep it in a folder of your own.";
  const std::wstring who = this_person();
  if (who.empty())
    return "Take that right away in the file's properties, under Security.";
  // The first line takes away what was given to somebody by name, and the second what comes from
  // the folder. No path has a quotation mark in it, and no user.
  const std::string file = "icacls \"" + narrow(whole(wide(path))) + "\" ";
  return "To take that away, type:\n" + file + "/reset\n" + file + "/inheritance:r /grant:r \"" +
         narrow(who) + ":F\"";
}

} // namespace

struct system_network::secret_lock::held {
  secrets::file_lock lock;
};
system_network::secret_lock::~secret_lock() { delete held_; }

std::optional<system_network::secret_lock> system_network::lock_secret(std::string_view path) {
  try {
    auto lock = secrets::lock(path);
    if (!lock)
      return std::nullopt;
    return secret_lock(new secret_lock::held{std::move(*lock)});
  } catch (const io_failure&) {
    // Where there can be no lock, everybody gets one that holds nothing: writing says why.
  }
  return secret_lock(nullptr);
}

std::optional<secret_file> system_network::read_secret(std::string_view path,
                                                       std::span<std::byte> out) {
  if (wide(path).empty())
    return std::nullopt;
  std::optional<secrets::found> found;
  bool good = false;
  try {
    found = secrets::read(path, out);
    good = true;
  } catch (const failure&) {
    // A folder, not this user's to open, or a name too long.
  }
  if (!good) {
    const DWORD what = ::GetFileAttributesW(wide(path).c_str());
    const bool folder = what != INVALID_FILE_ATTRIBUTES && (what & FILE_ATTRIBUTE_DIRECTORY) != 0;
    raise<io_failure>(folder ? secret_file_error::no_file : secret_file_error::cannot_read);
  }
  if (!found)
    return std::nullopt;
  // Of the file alone: who asks tells a person to change the file's rights.
  secret_file kept{.size = found->size,
                   .others_can_read = found->others_can_read == secrets::known::yes,
                   .others_can_write = found->others_can_write == secrets::known::yes &&
                                       found->because != secrets::error::folder_is_open};
  if (kept.others_can_read || kept.others_can_write)
    kept.mend = mend_of(path, found->because);
  return kept;
}

void system_network::write_secret(std::string_view path, std::span<const std::byte> bytes) {
  bool good = false;
  if (!wide(path).empty()) {
    try {
      // On a stick too, whose files everybody can read: `read_secret` says that then.
      secrets::replace(path, bytes, secrets::if_possible);
      good = true;
    } catch (const failure& e) {
      good = e.is(secrets::error::perhaps_lost); // the file is there
    }
  }
  if (!good)
    raise<io_failure>(secret_file_error::cannot_write);
}

} // namespace vtr::net
