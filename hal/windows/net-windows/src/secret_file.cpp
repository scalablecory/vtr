// The file that a system_network keeps a secret in. In a file of its own, so that a program that
// keeps none links nothing of it.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/net/system_network.hpp>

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

// A handle, closed when it goes.
struct opened {
  HANDLE handle;
  explicit opened(HANDLE made) noexcept : handle(made) {}
  ~opened() {
    if (there())
      (void)::CloseHandle(handle);
  }
  opened(const opened&) = delete;
  opened& operator=(const opened&) = delete;
  [[nodiscard]] bool there() const noexcept {
    return handle != INVALID_HANDLE_VALUE && handle != nullptr;
  }
};

// The path as Windows takes it; empty when it is no UTF-8.
std::wstring wide(std::string_view path) {
  const int size = static_cast<int>(path.size());
  std::wstring out(path.size(), L'\0'); // never more than the bytes
  out.resize(static_cast<std::size_t>(
      ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), size, out.data(), size)));
  return out;
}

// Who may open the file: the person who runs this program, the system and the administrators.
// By that person's own number, for "the owner" is the administrators' group when the program
// was started as an administrator. Empty when Windows does not say.
class only_for_us {
public:
  only_for_us() {
    HANDLE token = nullptr;
    if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token) == 0)
      return;
    const opened guard(token);
    alignas(TOKEN_USER) std::byte user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD size = 0;
    LPWSTR number = nullptr;
    if (::GetTokenInformation(token, TokenUser, user, sizeof user, &size) == 0 ||
        ::ConvertSidToStringSidW(reinterpret_cast<const TOKEN_USER*>(user)->User.Sid, &number) == 0)
      return;
    const std::wstring rule = std::wstring(L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FA;;;") + number + L")";
    (void)::LocalFree(number);
    (void)::ConvertStringSecurityDescriptorToSecurityDescriptorW(rule.c_str(), SDDL_REVISION_1,
                                                                 &rule_, nullptr);
    all_.lpSecurityDescriptor = rule_;
  }
  ~only_for_us() { (void)::LocalFree(rule_); }
  only_for_us(const only_for_us&) = delete;
  only_for_us& operator=(const only_for_us&) = delete;
  [[nodiscard]] SECURITY_ATTRIBUTES* get() noexcept { return rule_ != nullptr ? &all_ : nullptr; }

private:
  PSECURITY_DESCRIPTOR rule_ = nullptr;
  SECURITY_ATTRIBUTES all_{.nLength = sizeof(SECURITY_ATTRIBUTES),
                           .lpSecurityDescriptor = nullptr,
                           .bInheritHandle = FALSE};
};

// Makes `path` anew, which must not be there, and has it on the disk.
bool write_new(const std::wstring& path, std::span<const std::byte> bytes) {
  only_for_us rule;
  if (rule.get() == nullptr)
    return false;
  const opened file(::CreateFileW(path.c_str(), GENERIC_WRITE, 0, rule.get(), CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr));
  DWORD written = 0;
  const auto size = static_cast<DWORD>(bytes.size());
  return file.there() && ::WriteFile(file.handle, bytes.data(), size, &written, nullptr) != 0 &&
         written == size && ::FlushFileBuffers(file.handle) != 0;
}

// Writes the file whole, in the place of an old one if it `replaces`. False when it does not and
// there is one. Throws: cannot_write.
bool write_whole(std::string_view path, std::span<const std::byte> bytes, bool replaces) {
  const std::wstring to = wide(path);
  // Beside it, and with this process's number: two programs do not write into one file.
  const std::wstring made = to + L"." + std::to_wstring(::GetCurrentProcessId()) + L".new";
  (void)::DeleteFileW(made.c_str()); // of an earlier process with this number, which was ended
  if (to.empty() || !write_new(made, bytes)) {
    (void)::DeleteFileW(made.c_str());
    raise<io_failure>(secret_file_error::cannot_write);
  }
  const DWORD how = MOVEFILE_WRITE_THROUGH | (replaces ? MOVEFILE_REPLACE_EXISTING : 0U);
  if (::MoveFileExW(made.c_str(), to.c_str(), how) != 0)
    return true;
  const DWORD why = ::GetLastError();
  (void)::DeleteFileW(made.c_str());
  if (!replaces && (why == ERROR_ALREADY_EXISTS || why == ERROR_FILE_EXISTS))
    return false;
  raise<io_failure>(secret_file_error::cannot_write);
}

} // namespace

std::optional<secret_file> system_network::read_secret(std::string_view path,
                                                       std::span<std::byte> out) {
  const opened file(::CreateFileW(wide(path).c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
  const DWORD why = file.there() ? ERROR_SUCCESS : ::GetLastError();
  if (why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND) // or its directory is not there
    return std::nullopt;
  if (!file.there() || ::GetFileType(file.handle) != FILE_TYPE_DISK)
    raise<io_failure>(secret_file_error::cannot_read);
  DWORD size = 0;
  if (::ReadFile(file.handle, out.data(), static_cast<DWORD>(out.size()), &size, nullptr) == 0)
    raise<io_failure>(secret_file_error::cannot_read);
  return secret_file{.size = size, .others_can_read = false, .others_can_write = false};
}

void system_network::write_secret(std::string_view path, std::span<const std::byte> bytes) {
  (void)write_whole(path, bytes, true);
}
bool system_network::write_new_secret(std::string_view path, std::span<const std::byte> bytes) {
  return write_whole(path, bytes, false);
}

} // namespace vtr::net
