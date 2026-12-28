// secrets::path_for on Windows: the folder for what a program keeps for one user on one computer.
// In a file of its own, so that a program with a path of its own links nothing of it.
#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/secrets/file_calls.hpp>
#include <vtr/secrets/system.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace vtr::secrets {

namespace {

// Text that is no longer than 32767 letters, in Windows' form and back; empty when it is no text.
std::wstring wide(std::string_view text) {
  const int size = static_cast<int>(std::min<std::size_t>(text.size(), 32767));
  std::wstring out(static_cast<std::size_t>(size), L'\0');
  out.resize(static_cast<std::size_t>(
      std::max(0, ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size,
                                        out.data(), size))));
  return out;
}
std::string as_utf8(std::wstring_view text) {
  std::string out(text.size() * 3, '\0');
  out.resize(static_cast<std::size_t>(
      std::max(0, ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                                        static_cast<int>(text.size()), out.data(),
                                        static_cast<int>(out.size()), nullptr, nullptr))));
  return out;
}

} // namespace

std::string path_for(std::string_view program, std::string_view file) {
  file_steps::check_one_name(program);
  file_steps::check_one_name(file);
  std::wstring room(32768, L'\0');
  const DWORD size =
      ::GetEnvironmentVariableW(L"LOCALAPPDATA", room.data(), static_cast<DWORD>(room.size()));
  // A whole path: a disk's letter, or a computer's name.
  const std::wstring_view home = std::wstring_view(room).substr(0, size);
  if (size >= room.size() || !(home.starts_with(L"\\\\") || home.substr(0, 3).ends_with(L":\\")))
    raise<io_failure>(error::no_place);
  const std::wstring folder = std::wstring(home) + L"\\" + wide(program);
  std::string out = as_utf8(folder);
  if (out.empty() || folder.size() == home.size() + 1) // a name that is no text
    raise<invalid_argument>(errc::invalid_argument);
  if (::CreateDirectoryW(folder.c_str(), nullptr) == 0 && ::GetLastError() != ERROR_ALREADY_EXISTS)
    file_steps::refuse_to_write(::GetLastError() == ERROR_FILENAME_EXCED_RANGE ? outcome::too_long
                                : ::GetLastError() == ERROR_DISK_FULL          ? outcome::full
                                                                               : outcome::failed);
  out += '\\';
  out += file;
  return out;
}

} // namespace vtr::secrets
