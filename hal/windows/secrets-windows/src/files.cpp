// The calls of calls.hpp that work with files, over Windows'. The steps and their order are in
// file_calls.hpp.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/random/system.hpp>
#include <vtr/secrets/file_calls.hpp>
#include <vtr/secrets/system.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <aclapi.h>
#include <sddl.h>

namespace vtr::secrets {

namespace {

// A handle, closed when it goes.
class owned {
public:
  owned() noexcept = default;
  explicit owned(HANDLE handle) noexcept
      : handle_(handle == INVALID_HANDLE_VALUE ? nullptr : handle) {}
  owned(owned&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
  owned& operator=(owned&& other) noexcept {
    if (this != &other) {
      close();
      handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }
  ~owned() { close(); }
  [[nodiscard]] HANDLE get() const noexcept { return handle_; }
  [[nodiscard]] bool open() const noexcept { return handle_ != nullptr; }

private:
  void close() noexcept {
    if (handle_ != nullptr)
      (void)::CloseHandle(std::exchange(handle_, nullptr));
  }
  HANDLE handle_ = nullptr;
};

// Memory of Windows' own, given back when it goes.
template <class T>
struct local {
  T* what = nullptr;
  local() noexcept = default;
  local(const local&) = delete;
  local& operator=(const local&) = delete;
  ~local() { (void)::LocalFree(what); }
};

// The path as Windows takes it. One that is no UTF-8 is in the program's own code page, as the
// arguments of main() are.
std::wstring wide(std::string_view path) {
  const int size = static_cast<int>(std::min<std::size_t>(path.size(), 0x7fff'ffff));
  std::wstring out(path.size(), L'\0'); // never more than the bytes
  int made =
      ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), size, out.data(), size);
  if (made == 0)
    made = ::MultiByteToWideChar(CP_ACP, 0, path.data(), size, out.data(), size);
  out.resize(static_cast<std::size_t>(made));
  return out;
}

outcome why_not() noexcept {
  switch (::GetLastError()) {
  case ERROR_DISK_FULL:
  case ERROR_HANDLE_DISK_FULL:
  case ERROR_DISK_QUOTA_EXCEEDED:
    return outcome::full;
  case ERROR_FILE_EXISTS:
  case ERROR_ALREADY_EXISTS:
    return outcome::exists;
  default:
    return outcome::failed;
  }
}

// The person who runs this program. Not "the owner" of what it makes: that is the administrators'
// group when it was started as an administrator.
class ourselves {
public:
  ourselves() noexcept {
    HANDLE token = nullptr;
    if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token) == 0)
      return;
    const owned guard(token);
    DWORD size = 0;
    known_ = ::GetTokenInformation(token, TokenUser, room_, sizeof room_, &size) != 0;
  }
  [[nodiscard]] bool known() const noexcept { return known_; }
  [[nodiscard]] PSID number() const noexcept {
    return reinterpret_cast<const TOKEN_USER*>(room_)->User.Sid;
  }

private:
  alignas(TOKEN_USER) std::byte room_[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
  bool known_ = false;
};

// Who may open a new file: that person, the system and the administrators. Null when Windows does
// not say who that is.
class only_for_us {
public:
  only_for_us() {
    const ourselves us;
    local<wchar_t> number;
    if (!us.known() || ::ConvertSidToStringSidW(us.number(), &number.what) == 0)
      return;
    const std::wstring rule =
        std::wstring(L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FA;;;") + number.what + L")";
    (void)::ConvertStringSecurityDescriptorToSecurityDescriptorW(rule.c_str(), SDDL_REVISION_1,
                                                                 &rule_.what, nullptr);
    all_.lpSecurityDescriptor = rule_.what;
  }
  [[nodiscard]] SECURITY_ATTRIBUTES* get() noexcept {
    return rule_.what != nullptr ? &all_ : nullptr;
  }

private:
  local<void> rule_;
  SECURITY_ATTRIBUTES all_{.nLength = sizeof(SECURITY_ATTRIBUTES),
                           .lpSecurityDescriptor = nullptr,
                           .bInheritHandle = FALSE};
};

// Whether this is somebody else than the person, the system and the administrators. "Owner rights"
// is whoever owns the file, who is asked about on its own.
bool other(PSID who, const ourselves& us) noexcept {
  return ::EqualSid(who, us.number()) == 0 && ::IsWellKnownSid(who, WinLocalSystemSid) == 0 &&
         ::IsWellKnownSid(who, WinBuiltinAdministratorsSid) == 0 &&
         ::IsWellKnownSid(who, WinCreatorOwnerRightsSid) == 0;
}

// What the list of a file's rights gives to others. A line that takes a right away is passed over:
// what another line gave stays a yes.
rights given_by(PACL list, const ourselves& us) noexcept {
  // Who can change the list can do everything.
  constexpr DWORD all = GENERIC_ALL | WRITE_DAC | WRITE_OWNER;
  constexpr DWORD reads = all | GENERIC_READ | FILE_READ_DATA;
  constexpr DWORD writes = all | GENERIC_WRITE | FILE_WRITE_DATA | FILE_APPEND_DATA;
  rights out{known::no, known::no};
  bool strange = false;
  for (DWORD i = 0; i < list->AceCount; ++i) {
    void* line = nullptr;
    if (::GetAce(list, i, &line) == 0) {
      strange = true;
      continue;
    }
    const auto* head = static_cast<const ACE_HEADER*>(line);
    if ((head->AceFlags & INHERIT_ONLY_ACE) != 0 || head->AceType == ACCESS_DENIED_ACE_TYPE)
      continue;
    if (head->AceType != ACCESS_ALLOWED_ACE_TYPE) {
      strange = true;
      continue;
    }
    auto* allowed = static_cast<ACCESS_ALLOWED_ACE*>(line);
    if (!other(&allowed->SidStart, us))
      continue;
    if ((allowed->Mask & reads) != 0)
      out.others_can_read = known::yes;
    if ((allowed->Mask & writes) != 0)
      out.others_can_write = known::yes;
  }
  for (known* one : {&out.others_can_read, &out.others_can_write})
    if (strange && *one == known::no)
      *one = known::not_known;
  return out;
}

// Asks again for half a second while `call` is denied, as Windows does while somebody has the file
// open: another program that reads it, or a virus scanner for a moment.
template <class Call>
bool in_the_end(Call call) noexcept {
  for (int tries = 0; tries < 50; ++tries) {
    if (call())
      return true;
    const DWORD why = ::GetLastError();
    if (why != ERROR_ACCESS_DENIED && why != ERROR_SHARING_VIOLATION)
      return false;
    ::Sleep(10);
  }
  return false;
}

struct windows_files {
  using file = owned;
  using name = std::wstring;

  static outcome open(std::string_view path, file& out) {
    out = file(::CreateFileW(wide(path).c_str(), GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!out.open()) {
      const DWORD why = ::GetLastError();
      return why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND ? outcome::nothing
                                                                        : outcome::failed;
    }
    return ::GetFileType(out.get()) == FILE_TYPE_DISK ? outcome::done : outcome::failed;
  }

  static rights who_can(const file& of) noexcept {
    constexpr rights nobody_says{known::not_known, known::not_known};
    constexpr rights everybody{known::yes, known::yes};
    DWORD flags = 0;
    if (::GetVolumeInformationByHandleW(of.get(), nullptr, 0, nullptr, nullptr, &flags, nullptr,
                                        0) != 0 &&
        (flags & FILE_PERSISTENT_ACLS) == 0)
      return everybody; // FAT
    const ourselves us;
    PSID owner = nullptr;
    PACL list = nullptr;
    local<void> both;
    if (!us.known() ||
        ::GetSecurityInfo(of.get(), SE_FILE_OBJECT,
                          OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr,
                          &list, nullptr, &both.what) != ERROR_SUCCESS)
      return nobody_says;
    // No list is no limit, and whoever owns the file can change the list.
    if (list == nullptr || (owner != nullptr && other(owner, us)))
      return everybody;
    return given_by(list, us);
  }

  static std::optional<std::size_t> read(const file& from, std::span<std::byte> room) noexcept {
    DWORD some = 0;
    const auto most = static_cast<DWORD>(std::min<std::size_t>(room.size(), 1u << 30));
    if (::ReadFile(from.get(), room.data(), most, &some, nullptr) == 0)
      return std::nullopt;
    return some;
  }

  static outcome make_beside(std::string_view path, file& out, name& made) {
    const std::wstring to = wide(path);
    only_for_us rule;
    random::system_source chance;
    for (int tries = 0; tries < 8 && rule.get() != nullptr && !to.empty(); ++tries) {
      std::array<std::byte, 8> drawn;
      if (!chance.fill(drawn))
        return outcome::failed;
      made = to + L".";
      for (const std::byte one : drawn) {
        made += L"0123456789abcdef"[std::to_integer<unsigned>(one >> 4)];
        made += L"0123456789abcdef"[std::to_integer<unsigned>(one & std::byte{15})];
      }
      made += L".new";
      out = file(::CreateFileW(made.c_str(), GENERIC_WRITE, 0, rule.get(), CREATE_NEW,
                               FILE_ATTRIBUTE_NORMAL, nullptr));
      if (out.open())
        return outcome::done;
      if (::GetLastError() != ERROR_FILE_EXISTS)
        return why_not();
    }
    return outcome::failed;
  }

  static outcome write(const file& to, std::span<const std::byte> bytes) noexcept {
    while (!bytes.empty()) {
      DWORD some = 0;
      const auto most = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 1u << 30));
      if (::WriteFile(to.get(), bytes.data(), most, &some, nullptr) == 0)
        return why_not();
      if (some == 0)
        return outcome::failed;
      bytes = bytes.subspan(some);
    }
    return outcome::done;
  }

  static outcome flush(const file& of) noexcept {
    return ::FlushFileBuffers(of.get()) != 0 ? outcome::done : why_not();
  }

  static outcome give_name(const name& made, std::string_view path, bool replace) {
    const std::wstring to = wide(path);
    const DWORD how = MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0);
    return in_the_end([&] { return ::MoveFileExW(made.c_str(), to.c_str(), how) != 0; })
               ? outcome::done
               : why_not();
  }

  // MOVEFILE_WRITE_THROUGH has done it.
  static outcome flush_name(std::string_view) noexcept { return outcome::done; }

  static void remove(const name& made) noexcept {
    (void)in_the_end([&] { return ::DeleteFileW(made.c_str()) != 0; });
  }
};
static_assert(file_calls<windows_files>);

} // namespace

std::optional<kept> read(std::string_view path, std::size_t most) {
  windows_files calls;
  return file_steps::read(calls, path, most);
}
std::optional<found> read(std::string_view path, std::span<std::byte> room) {
  windows_files calls;
  return file_steps::read(calls, path, room);
}
void make(std::string_view path, std::span<const std::byte> content, privacy rights) {
  windows_files calls;
  file_steps::make(calls, path, content, rights);
}
void replace(std::string_view path, std::span<const std::byte> content, privacy rights) {
  windows_files calls;
  file_steps::replace(calls, path, content, rights);
}
bytes detail::read_or_make(std::string_view path, drawer draw) {
  windows_files calls;
  return file_steps::read_or_make(calls, path, [&] { return draw.call(draw.function); });
}
bytes detail::read_closed(std::string_view path) {
  windows_files calls;
  auto there = file_steps::read_closed(calls, path);
  if (!there)
    raise<state_conflict>(error::not_there);
  return std::move(*there);
}

file_lock::~file_lock() {
  if (what_ != none)
    (void)::CloseHandle(reinterpret_cast<HANDLE>(what_)); // which removes the file
}
std::optional<file_lock> lock(std::string_view path) {
  const std::wstring beside = wide(path) + L".lock";
  only_for_us rule;
  const HANDLE file = ::CreateFileW(beside.c_str(), GENERIC_WRITE | DELETE, 0, rule.get(),
                                    OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
  if (file != INVALID_HANDLE_VALUE)
    return file_lock(reinterpret_cast<std::intptr_t>(file));
  // It is open elsewhere, or is just being removed, which Windows calls a denied access. That is
  // also its word where this program may make no file: writing the secret says so then.
  const DWORD why = ::GetLastError();
  if (why == ERROR_SHARING_VIOLATION || why == ERROR_ACCESS_DENIED)
    return std::nullopt;
  return file_lock(file_lock::none);
}

} // namespace vtr::secrets
