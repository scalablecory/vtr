// The file that a system_network keeps a secret in. In a file of its own, so that a program that
// keeps none links nothing of it.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/random/system.hpp>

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

// Makes a file beside `path` for us alone, open for writing, and puts its name into `made`. The
// name is drawn: nobody else writes there, in this process or another. Null when there is none.
HANDLE open_beside(const std::wstring& path, std::wstring& made) {
  only_for_us rule;
  random::system_source chance;
  for (int tries = 0; tries < 8 && rule.get() != nullptr && !path.empty(); ++tries) {
    std::array<std::byte, 8> drawn;
    if (!chance.fill(drawn))
      return nullptr;
    made = path + L".";
    for (const std::byte one : drawn) {
      made += L"0123456789abcdef"[std::to_integer<unsigned>(one >> 4)];
      made += L"0123456789abcdef"[std::to_integer<unsigned>(one & std::byte{15})];
    }
    made += L".new";
    const HANDLE file = ::CreateFileW(made.c_str(), GENERIC_WRITE, 0, rule.get(), CREATE_NEW,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE)
      return file;
    if (::GetLastError() != ERROR_FILE_EXISTS)
      return nullptr;
  }
  return nullptr;
}

// Gives the file `made` the name `to`, in the place of what has it. Windows denies that while
// somebody reads the old file, as another server or a virus scanner does for a moment: so it is
// asked for half a second.
bool replace(const std::wstring& made, const std::wstring& to) noexcept {
  for (int tries = 0; tries < 50; ++tries) {
    if (::MoveFileExW(made.c_str(), to.c_str(),
                      MOVEFILE_WRITE_THROUGH | MOVEFILE_REPLACE_EXISTING) != 0)
      return true;
    const DWORD why = ::GetLastError();
    if (why != ERROR_ACCESS_DENIED && why != ERROR_SHARING_VIOLATION)
      return false;
    ::Sleep(10);
  }
  return false;
}

} // namespace

system_network::secret_lock::~secret_lock() {
  if (file_ != nullptr)
    (void)::CloseHandle(file_); // which removes the file
}
std::optional<system_network::secret_lock> system_network::lock_secret(std::string_view path) {
  const std::wstring beside = wide(path) + L".lock";
  only_for_us rule;
  const HANDLE file = ::CreateFileW(beside.c_str(), GENERIC_WRITE | DELETE, 0, rule.get(),
                                    OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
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
  const std::wstring to = wide(path);
  std::wstring made;
  bool good = false;
  {
    const opened file(open_beside(to, made));
    if (!file.there())
      raise<io_failure>(secret_file_error::cannot_write);
    DWORD written = 0;
    const auto size = static_cast<DWORD>(bytes.size());
    good = ::WriteFile(file.handle, bytes.data(), size, &written, nullptr) != 0 &&
           written == size && ::FlushFileBuffers(file.handle) != 0;
  }
  if (!good || !replace(made, to)) {
    (void)::DeleteFileW(made.c_str());
    raise<io_failure>(secret_file_error::cannot_write);
  }
}

} // namespace vtr::net
