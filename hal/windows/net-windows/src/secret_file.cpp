// The file that a system_network keeps a secret in: secrets' calls, with this network's errors, and
// a lock of its own. In a file of its own, so that a program that keeps none links nothing of it.
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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

} // namespace

system_network::secret_lock::~secret_lock() {
  if (file_ != nullptr)
    (void)::CloseHandle(file_); // which removes the file
}
// Not secrets::lock, whose file stays in the folder, and which is one for all files there.
std::optional<system_network::secret_lock> system_network::lock_secret(std::string_view path) {
  const std::wstring beside = wide(path) + L".lock";
  // Nobody else can open it while it is there, so it needs no access list.
  const HANDLE file = ::CreateFileW(beside.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS,
                                    FILE_FLAG_DELETE_ON_CLOSE, nullptr);
  if (file != INVALID_HANDLE_VALUE)
    return secret_lock(file);
  // It is open elsewhere, or is just being removed, which Windows calls a denied access. That is
  // also its word where this program may make no file: writing the secret says so then.
  const DWORD why = ::GetLastError();
  if (why == ERROR_SHARING_VIOLATION || why == ERROR_ACCESS_DENIED)
    return std::nullopt;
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
    // A folder, not this user's to open, or a name too long: one error here.
  }
  if (!good)
    raise<io_failure>(secret_file_error::cannot_read);
  if (!found)
    return std::nullopt;
  return secret_file{.size = found->size, .others_can_read = false, .others_can_write = false};
}

void system_network::write_secret(std::string_view path, std::span<const std::byte> bytes) {
  bool good = false;
  if (!wide(path).empty()) {
    try {
      // On a stick too, whose files everybody can read.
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
