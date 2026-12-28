// The calls of calls.hpp that work with files, over Windows'. The steps and their order are in
// file_calls.hpp.
#include "link_target.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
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
#include <winioctl.h>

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

// The same back. Nothing for a name that is no text, which Windows allows.
std::optional<std::string> as_utf8(std::wstring_view path) {
  const int size = static_cast<int>(path.size());
  std::string out(path.size() * 3, '\0'); // never more than that
  const int made =
      ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path.data(), size, out.data(),
                            static_cast<int>(out.size()), nullptr, nullptr);
  if (made == 0)
    return std::nullopt;
  out.resize(static_cast<std::size_t>(made));
  return out;
}

// A path as its folder, with what parts them at its end, and the name in it.
struct parts {
  std::wstring folder;
  std::wstring name;
};
parts parts_of(const std::wstring& path) {
  const std::size_t end = path.find_last_of(L"\\/:");
  if (end == std::wstring::npos)
    return {L".\\", path};
  return {path.substr(0, end + 1), path.substr(end + 1)};
}

// How long the path is when it is written out from its disk on.
std::size_t full_size(const std::wstring& path) noexcept {
  const DWORD with_end = ::GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
  return with_end == 0 ? path.size() : with_end - 1;
}
constexpr std::size_t most_of_a_path = MAX_PATH - 1;
constexpr std::size_t most_of_a_name = 255;

// The name in front of the drawn part: cut, if the whole would be longer than Windows takes.
std::wstring short_enough(const parts& path) {
  const std::size_t folder = full_size(path.folder);
  const std::size_t room = most_of_a_path > folder ? most_of_a_path - folder : 0;
  const std::size_t whole = std::min(room, most_of_a_name);
  return path.name.substr(0, whole > new_name::added ? whole - new_name::added : 0);
}

// What ERROR_PATH_NOT_FOUND means: Windows says it of a path that is too long, too.
outcome no_such_folder(const std::wstring& path, outcome otherwise) noexcept {
  return full_size(path) > most_of_a_path ? outcome::too_long : otherwise;
}

outcome why_not() noexcept {
  switch (::GetLastError()) {
  case ERROR_FILENAME_EXCED_RANGE:
    return outcome::too_long;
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

// The service that owns Windows' own folders.
bool installer(PSID who) noexcept {
  constexpr std::array<DWORD, 6> number{80,         956008885,  3418522649,
                                        1831038044, 1853292631, 2271478464};
  constexpr SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
  if (*::GetSidSubAuthorityCount(who) != number.size() ||
      !std::ranges::equal(::GetSidIdentifierAuthority(who)->Value, nt.Value))
    return false;
  for (DWORD i = 0; i < number.size(); ++i)
    if (*::GetSidSubAuthority(who, i) != number[i])
      return false;
  return true;
}

// Whether this is somebody else than the person, the system and the administrators. "Owner rights"
// is whoever owns the file, who is asked about on its own.
bool other(PSID who, const ourselves& us) noexcept {
  return ::EqualSid(who, us.number()) == 0 && ::IsWellKnownSid(who, WinLocalSystemSid) == 0 &&
         ::IsWellKnownSid(who, WinBuiltinAdministratorsSid) == 0 &&
         ::IsWellKnownSid(who, WinCreatorOwnerRightsSid) == 0 && !installer(who);
}

// Who can change the list of rights can do everything.
constexpr DWORD everything = GENERIC_ALL | WRITE_DAC | WRITE_OWNER;

// What the list of a file's rights gives to others: whether one of the rights in `reads`, and in
// `writes`. A line that takes a right away is passed over: what another line gave stays a yes.
rights given_by(PACL list, const ourselves& us, DWORD reads, DWORD writes) noexcept {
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

constexpr DWORD share_all = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

// Whether others can take away what lies in this folder, or the folder's own rights. Who may only
// make new files there cannot: our file's own rights keep them out. A folder that is a second name
// of another one (a junction) has rights of its own, and both count: with either one, others
// choose which file is found.
known others_in(const std::wstring& folder) noexcept {
  const ourselves us;
  if (!us.known())
    return known::not_known;
  known out = known::no;
  for (const DWORD itself : {DWORD{0}, DWORD{FILE_FLAG_OPEN_REPARSE_POINT}}) {
    const owned one(::CreateFileW(folder.c_str(), READ_CONTROL, share_all, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_BACKUP_SEMANTICS | itself, nullptr));
    PSID owner = nullptr;
    PACL list = nullptr;
    local<void> both;
    known can = known::not_known;
    if (one.open() &&
        ::GetSecurityInfo(one.get(), SE_FILE_OBJECT,
                          OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr,
                          &list, nullptr, &both.what) == ERROR_SUCCESS)
      can = list == nullptr || (owner != nullptr && other(owner, us))
                ? known::yes
                : given_by(list, us, 0, everything | FILE_DELETE_CHILD).others_can_write;
    if (can == known::yes)
      return can;
    if (can == known::not_known)
      out = can;
  }
  return out;
}

// The disk of a whole path, or the server's share: "C:", "\\?\C:", "\\server\share".
std::wstring disk_of(const std::wstring& folder) {
  std::wstring whole(full_size(folder) + 1, L'\0');
  whole.resize(
      ::GetFullPathNameW(folder.c_str(), static_cast<DWORD>(whole.size()), whole.data(), nullptr));
  std::size_t end = whole.find(L'\\');
  if (whole.starts_with(L"\\\\")) {
    end = whole.find(L'\\', 2);
    if (end != whole.npos)
      end = whole.find(L'\\', end + 1);
  }
  return whole.substr(0, end);
}

// `path`, and what is behind it when it is a symbolic link, up to what is none. Empty when Windows
// has no way to follow one, as it cannot one that Linux made, or when they go in a circle. What is
// kept in a cloud, or packed, is no link: Windows has a bit that tells them from each other.
std::vector<std::wstring> links_of(const std::wstring& path) {
  constexpr std::size_t most = 63; // as Windows' own
  std::vector<std::wstring> out{path};
  std::vector<std::byte> room(MAXIMUM_REPARSE_DATA_BUFFER_SIZE);
  while (out.size() <= most) {
    const std::wstring last = out.back();
    const owned one(
        ::CreateFileW(last.c_str(), FILE_READ_ATTRIBUTES, share_all, nullptr, OPEN_EXISTING,
                      FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    FILE_ATTRIBUTE_TAG_INFO about{};
    if (!one.open() ||
        ::GetFileInformationByHandleEx(one.get(), FileAttributeTagInfo, &about, sizeof about) ==
            0 ||
        (about.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 ||
        !IsReparseTagNameSurrogate(about.ReparseTag) ||
        about.ReparseTag == IO_REPARSE_TAG_MOUNT_POINT) // a folder's second name
      return out;
    DWORD size = 0;
    if (::DeviceIoControl(one.get(), FSCTL_GET_REPARSE_POINT, nullptr, 0, room.data(),
                          static_cast<DWORD>(room.size()), &size, nullptr) == 0)
      return {};
    const std::wstring folder = parts_of(last).folder;
    auto to = link_target(std::span(room).first(size), folder, disk_of(folder));
    if (!to)
      return {};
    out.push_back(std::move(*to));
  }
  return {};
}

struct windows_files {
  using file = owned;
  using name = std::wstring;

  static outcome open(std::string_view path, file& out) {
    const std::wstring its = wide(path);
    // A folder is denied too, and for good.
    const DWORD kind = ::GetFileAttributesW(its.c_str());
    if (kind != INVALID_FILE_ATTRIBUTES && (kind & FILE_ATTRIBUTE_DIRECTORY) != 0)
      return outcome::failed;
    if (parts_of(its).name.size() > most_of_a_name)
      return outcome::too_long;
    if (!in_the_end([&] {
          out = file(::CreateFileW(its.c_str(), GENERIC_READ, share_all, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr));
          return out.open();
        })) {
      const DWORD why = ::GetLastError();
      if (why != ERROR_FILE_NOT_FOUND && why != ERROR_PATH_NOT_FOUND)
        return why == ERROR_FILENAME_EXCED_RANGE ? outcome::too_long : outcome::failed;
      // Windows also says so of a link that it cannot follow, on a disk of Linux'.
      if (links_of(its).empty())
        return outcome::failed;
      return why == ERROR_PATH_NOT_FOUND ? no_such_folder(its, outcome::nothing) : outcome::nothing;
    }
    return ::GetFileType(out.get()) == FILE_TYPE_DISK ? outcome::done : outcome::failed;
  }

  // A group is others here, whatever the program says: an access list names each group, and none of
  // them is the folder's.
  static known others_in_folder(std::string_view path, bool /*with_group*/) {
    const auto way = links_of(wide(path));
    known out = way.empty() ? known::not_known : known::no;
    for (const std::wstring& one : way) {
      const known here = others_in(parts_of(one).folder);
      if (here == known::yes)
        return here;
      if (here == known::not_known)
        out = here;
    }
    return out;
  }

  static std::optional<std::string> follow(std::string_view path) {
    const auto way = links_of(wide(path));
    if (way.empty())
      return std::nullopt;
    return way.size() == 1 ? std::string(path) : as_utf8(way.back());
  }

  static rights who_can(const file& of, bool /*with_group*/) noexcept {
    constexpr rights nobody_says{known::not_known, known::not_known};
    constexpr rights everybody{known::yes, known::yes};
    DWORD flags = 0;
    if (::GetVolumeInformationByHandleW(of.get(), nullptr, 0, nullptr, nullptr, &flags, nullptr,
                                        0) != 0 &&
        (flags & FILE_PERSISTENT_ACLS) == 0)
      return {known::yes, known::yes, error::no_rights_here}; // FAT
    const ourselves us;
    PSID owner = nullptr;
    PACL list = nullptr;
    local<void> both;
    if (!us.known() ||
        ::GetSecurityInfo(of.get(), SE_FILE_OBJECT,
                          OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr,
                          &list, nullptr, &both.what) != ERROR_SUCCESS)
      return nobody_says;
    // Whoever owns the file can change the list, and no list is no limit.
    if (owner != nullptr && other(owner, us))
      return {known::yes, known::yes, error::somebody_elses};
    if (list == nullptr)
      return everybody;
    return given_by(list, us, everything | GENERIC_READ | FILE_READ_DATA,
                    everything | GENERIC_WRITE | FILE_WRITE_DATA | FILE_APPEND_DATA);
  }

  static std::optional<std::size_t> read(const file& from, std::span<std::byte> room) noexcept {
    DWORD some = 0;
    const auto most = static_cast<DWORD>(std::min<std::size_t>(room.size(), 1u << 30));
    if (::ReadFile(from.get(), room.data(), most, &some, nullptr) == 0)
      return std::nullopt;
    return some;
  }

  static outcome make_beside(std::string_view path, file& out, name& made) {
    const parts to = parts_of(wide(path));
    if (to.name.size() > most_of_a_name)
      return outcome::too_long;
    const std::wstring front = to.folder + short_enough(to);
    only_for_us rule;
    random::system_source chance;
    for (int tries = 0; tries < 8 && rule.get() != nullptr && !to.name.empty(); ++tries) {
      std::array<std::byte, new_name::digits / 2> drawn;
      if (!chance.fill(drawn))
        return outcome::failed;
      made = front + new_name::drawn<wchar_t>(drawn);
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
    if (in_the_end([&] { return ::MoveFileExW(made.c_str(), to.c_str(), how) != 0; }))
      return outcome::done;
    switch (::GetLastError()) {
    case ERROR_FILE_NOT_FOUND:
      return outcome::nothing;
    case ERROR_PATH_NOT_FOUND:
      return no_such_folder(to, outcome::nothing);
    default:
      return why_not();
    }
  }

  // Who gave the name has waited for the disk (MOVEFILE_WRITE_THROUGH). For a file that another
  // program made just now there is no call that promises it. NTFS writes the file's names with its
  // content, so that is asked for, where this program may.
  static outcome flush_name(std::string_view path) {
    const file one(::CreateFileW(wide(path).c_str(), GENERIC_WRITE, share_all, nullptr,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    return !one.open() || ::FlushFileBuffers(one.get()) != 0 ? outcome::done : outcome::failed;
  }

  static void remove(const name& made) noexcept {
    (void)in_the_end([&] { return ::DeleteFileW(made.c_str()) != 0; });
  }

  static void sweep(std::string_view path) {
    constexpr ULONGLONG a_minute = 60ull * 10'000'000; // in pieces of 100 ns
    const parts its = parts_of(wide(path));
    const std::wstring front = short_enough(its);
    FILETIME now{};
    ::GetSystemTimeAsFileTime(&now);
    const auto number = [](const FILETIME& time) {
      return ULARGE_INTEGER{{time.dwLowDateTime, time.dwHighDateTime}}.QuadPart;
    };
    WIN32_FIND_DATAW one{};
    const HANDLE all = ::FindFirstFileW((its.folder + front + L".*.new").c_str(), &one);
    if (all == INVALID_HANDLE_VALUE)
      return;
    do {
      if (new_name::is_one<wchar_t>(one.cFileName, front) &&
          (one.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
          number(one.ftLastWriteTime) + a_minute < number(now))
        (void)::DeleteFileW((its.folder + one.cFileName).c_str());
    } while (::FindNextFileW(all, &one) != 0);
    (void)::FindClose(all);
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
detail::answer detail::read_or_make(std::string_view path, drawer draw, privacy rights) {
  windows_files calls;
  return file_steps::read_or_make(calls, path, [&] { return draw.call(draw.function); }, rights);
}
bytes detail::read_closed(std::string_view path, privacy /*rights*/) {
  windows_files calls;
  auto there = file_steps::read_closed(calls, path);
  if (!there)
    raise<state_conflict>(error::not_there);
  return std::move(*there);
}

file_lock::~file_lock() {
  if (what_ != none)
    (void)::CloseHandle(reinterpret_cast<HANDLE>(what_)); // which lets it go
}
std::optional<file_lock> lock(std::string_view path) {
  const auto real = windows_files::follow(path);
  if (!real)
    raise<io_failure>(error::cannot_lock);
  // It stays where it is: removed, it could be gone while the next program is opening it.
  const std::wstring beside = parts_of(wide(*real)).folder + L".vtr-secrets-lock";
  only_for_us rule;
  HANDLE file = INVALID_HANDLE_VALUE;
  if (rule.get() == nullptr || !in_the_end([&] {
        file = ::CreateFileW(beside.c_str(), GENERIC_READ | GENERIC_WRITE, share_all, rule.get(),
                             OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN, nullptr);
        return file != INVALID_HANDLE_VALUE;
      }))
    raise<io_failure>(error::cannot_lock);
  file_lock made(reinterpret_cast<std::intptr_t>(file));
  // The lock itself, and not who has the file open: a virus scanner may, for a moment.
  OVERLAPPED at{};
  if (::LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &at) != 0)
    return made;
  if (::GetLastError() != ERROR_LOCK_VIOLATION && ::GetLastError() != ERROR_IO_PENDING)
    raise<io_failure>(error::cannot_lock);
  return std::nullopt;
}

} // namespace vtr::secrets
