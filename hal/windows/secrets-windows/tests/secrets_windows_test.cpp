// The calls of <vtr/secrets/system.hpp> on Windows' own files, in a folder of this test's own, and
// at a console that shows nowhere. The steps between them are tested over made-up ones, in secrets'
// tests. What a full disk and one with FAT do is not tried here: neither can be made without
// changing the computer.
#include "../src/link_target.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/random/system.hpp>
#include <vtr/secrets/error.hpp>
#include <vtr/secrets/system.hpp>
#include <vtr/testing/testing.hpp>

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

using namespace vtr;
using secrets::error;
using secrets::known;

namespace {

std::string drawn_name() {
  std::array<std::byte, 8> drawn{};
  random::system_source chance;
  REQUIRE(chance.fill(drawn));
  std::string out;
  for (const std::byte one : drawn)
    out += static_cast<char>('a' + (std::to_integer<int>(one) & 15));
  return out;
}

// A directory of this test's own, which goes with it.
struct directory {
  std::filesystem::path path =
      std::filesystem::temp_directory_path() / ("vtr-secrets-" + drawn_name());
  directory() { std::filesystem::create_directory(path); }
  ~directory() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
  directory(const directory&) = delete;
  directory& operator=(const directory&) = delete;
  [[nodiscard]] std::string operator/(std::u8string_view name) const {
    const std::u8string all = (path / name).u8string();
    return {all.begin(), all.end()};
  }
  [[nodiscard]] std::size_t files() const {
    std::size_t count = 0;
    for ([[maybe_unused]] const auto& each : std::filesystem::directory_iterator(path))
      ++count;
    return count;
  }
};

std::span<const std::byte> bytes_of(std::string_view text) {
  return std::as_bytes(std::span(text));
}

template <class Call>
std::optional<error> refusal_of(Call call) {
  try {
    call();
  } catch (const failure& e) {
    for (const auto& each : errors_of(error{}).entries)
      if (e.is(each.code))
        return each.code;
  }
  return std::nullopt;
}

std::string read_or_make(const std::string& path) {
  return std::string(secrets::read_or_make(path, [] {
                       std::array<std::byte, 32> drawn{};
                       random::system_source chance;
                       if (!chance.fill(drawn))
                         raise<io_failure>(errc::io_failure);
                       return drawn;
                     }).text());
}

// Gives the file this list of rights, in Windows' own notation.
bool set_rights(const directory& at, std::wstring_view name, const wchar_t* rule) {
  PSECURITY_DESCRIPTOR all = nullptr;
  if (::ConvertStringSecurityDescriptorToSecurityDescriptorW(rule, SDDL_REVISION_1, &all,
                                                             nullptr) == 0)
    return false;
  const bool done = ::SetFileSecurityW((at.path / name).c_str(), DACL_SECURITY_INFORMATION, all);
  (void)::LocalFree(all);
  return done;
}

} // namespace

TEST_CASE("secrets windows: made once, for its user alone, and read after that") {
  const directory at;
  const std::string path = at / u8"schl\u00fcssel.key";
  const std::string first = read_or_make(path);
  CHECK_EQ(first.size(), 32u);
  CHECK(read_or_make(path) == first);
  CHECK_EQ(at.files(), 1u);
  CHECK(std::filesystem::exists(at.path / L"schl\u00fcssel.key"));
  const auto there = secrets::read(path);
  REQUIRE(there.has_value());
  CHECK(there->others_can_read == known::no && there->others_can_write == known::no);
  secrets::replace(path, bytes_of("another"));
  CHECK_EQ(secrets::read(path)->content.text(), "another");
  CHECK(refusal_of([&] { secrets::make(path, bytes_of("x")); }) == error::already_there);
  CHECK_EQ(at.files(), 1u);
}

TEST_CASE("secrets windows: a file that others can use is refused, and stays") {
  const directory at;
  const std::string path = at / u8"a.key";
  const std::string first = read_or_make(path);
  struct one_case {
    const wchar_t* rule;
    known read, write;
  };
  // WD: everybody. BU: all users of the computer. FR, FW: reading, writing. OW: the owner's rights.
  constexpr auto yes = known::yes, no = known::no;
  for (const one_case& one : {
           one_case{L"D:P(A;;FA;;;OW)(A;;FR;;;WD)", yes, no},
           one_case{L"D:P(A;;FA;;;OW)(A;;FR;;;BU)", yes, no},
           one_case{L"D:P(A;;FA;;;OW)(A;;FW;;;BU)", no, yes},
           one_case{L"D:P(A;;FA;;;OW)(A;;FA;;;WD)", yes, yes},
           one_case{L"D:P(A;;FA;;;OW)(A;;WD;;;BU)", yes, yes}, // the right to change the list
       }) {
    REQUIRE(set_rights(at, L"a.key", one.rule));
    const auto there = secrets::read(path);
    REQUIRE(there.has_value());
    CHECK(there->others_can_read == one.read);
    CHECK(there->others_can_write == one.write);
    CHECK(there->content.text() == first);
    CHECK(refusal_of([&] { (void)read_or_make(path); }) == error::others_can_use);
  }
  REQUIRE(set_rights(at, L"a.key", L"D:P(A;;FA;;;OW)(A;;FA;;;SY)(A;;FA;;;BA)"));
  CHECK(read_or_make(path) == first);
  // The right to see that it is there and how long it is, is none to its content.
  REQUIRE(set_rights(at, L"a.key", L"D:P(A;;FA;;;OW)(A;;0x100080;;;BU)"));
  CHECK(read_or_make(path) == first);
}

TEST_CASE("secrets windows: what the refusal tells a person to type helps") {
  const directory at;
  const std::string path = at / u8"a kept.key";
  const std::string first = read_or_make(path);
  // Everybody by name, and all users by the folder.
  REQUIRE(set_rights(at, L"", L"D:P(A;OICI;FA;;;OW)(A;OICI;FR;;;BU)"));
  REQUIRE(set_rights(at, L"a kept.key", L"D:P(A;;FA;;;OW)(A;;FR;;;WD)"));
  std::string said;
  try {
    (void)read_or_make(path);
  } catch (const failure& e) {
    said = e.what();
  }
  // As a person does it: the file's path and their own name for the two words in capitals.
  const auto typed = [&](std::wstring line) {
    REQUIRE(said.find(std::string(line.begin(), line.end())) != std::string::npos);
    line.replace(line.find(L"FILE"), 4, L"\"" + (at.path / L"a kept.key").wstring() + L"\"");
    if (const std::size_t you = line.find(L"YOU:F"); you != line.npos)
      line.replace(you, 5, L"\"%USERNAME%:F\"");
    return ::_wsystem((line + L" >nul 2>&1").c_str());
  };
  CHECK_EQ(typed(L"icacls FILE /reset"), 0);
  CHECK(refusal_of([&] { (void)read_or_make(path); }) == error::others_can_use); // not that alone
  CHECK_EQ(typed(L"icacls FILE /inheritance:r /grant:r YOU:F"), 0);
  CHECK(read_or_make(path) == first);
}

TEST_CASE("secrets windows: an ordinary file has the rights of its folder, which Windows names") {
  const directory at;
  std::ofstream(at.path / "plain") << "x";
  const auto there = secrets::read(at / u8"plain");
  REQUIRE(there.has_value());
  CHECK(there->others_can_read != known::not_known);
  const auto windows = secrets::read("C:\\Windows\\System32\\drivers\\etc\\hosts");
  if (!windows)
    SKIP("Windows is not on C:");
  CHECK(windows->others_can_read == known::yes);
}

TEST_CASE("secrets windows: what is no file, and where nothing can be made") {
  const directory at;
  const std::string folder = at / u8"";
  std::filesystem::create_directory(at.path / "folder");
  CHECK(refusal_of([&] { (void)read_or_make(at / u8"folder"); }) == error::cannot_read);
  CHECK(refusal_of([&] { (void)read_or_make("NUL"); }) == error::cannot_read);
  std::ofstream(at.path / "empty").flush();
  REQUIRE(set_rights(at, L"empty", L"D:P(A;;FA;;;OW)"));
  CHECK(refusal_of([&] { (void)read_or_make(at / u8"empty"); }) == error::empty);
  CHECK(refusal_of([&] { (void)read_or_make(at / u8"no/a.key"); }) == error::cannot_write);
  CHECK(refusal_of([&] { (void)read_or_make(""); }) == error::cannot_write);
  CHECK(refusal_of([&] { secrets::replace(at / u8"folder", bytes_of("x")); }) ==
        error::cannot_write);
  CHECK(!secrets::read(at / u8"no/a.key").has_value());
  CHECK_EQ(at.files(), 2u);
}

TEST_CASE("secrets windows: threads that make it at once all have the same") {
  const directory at;
  for (int round = 0; round < 20; ++round) {
    const std::string path = at / u8"a.key" + std::to_string(round);
    std::array<std::string, 6> all;
    std::atomic<int> failed = 0;
    {
      std::vector<std::jthread> threads;
      for (auto& one : all)
        threads.emplace_back([&] {
          try {
            one = read_or_make(path);
          } catch (const failure&) {
            ++failed;
          }
        });
    }
    CHECK_EQ(failed.load(), 0);
    CHECK_EQ(std::set<std::string>(all.begin(), all.end()).size(), 1u);
  }
  CHECK_EQ(at.files(), 20u);
}

TEST_CASE("secrets windows: it is replaced while somebody reads it for a moment") {
  const directory at;
  const std::string path = at / u8"a.key";
  secrets::make(path, bytes_of("old"));
  const HANDLE reader = ::CreateFileW((at.path / "a.key").c_str(), GENERIC_READ, FILE_SHARE_READ,
                                      nullptr, OPEN_EXISTING, 0, nullptr);
  REQUIRE(reader != INVALID_HANDLE_VALUE);
  const std::jthread ends([&] {
    ::Sleep(100);
    (void)::CloseHandle(reader);
  });
  secrets::replace(path, bytes_of("new"));
  CHECK_EQ(secrets::read(path)->content.text(), "new");
}

TEST_CASE("secrets windows: it is read though somebody has it to themselves for a moment") {
  const directory at;
  const std::string path = at / u8"a.key";
  const std::string first = read_or_make(path);
  const HANDLE alone = ::CreateFileW((at.path / "a.key").c_str(), GENERIC_READ, 0, nullptr,
                                     OPEN_EXISTING, 0, nullptr);
  REQUIRE(alone != INVALID_HANDLE_VALUE);
  const std::jthread ends([&] {
    ::Sleep(100);
    (void)::CloseHandle(alone);
  });
  CHECK(read_or_make(path) == first);
}

TEST_CASE("secrets windows: a link leads to the file, and stays") {
  const auto make_link = [](const directory& in) {
    constexpr DWORD without_rights = 2; // SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
    return ::CreateSymbolicLinkW((in.path / "link").c_str(), L"r\u00e9el.key", without_rights) != 0;
  };
  bool may = false;
  {
    const directory trial;
    may = make_link(trial);
  }
  if (!may)
    SKIP("this Windows lets no user make a link");
  const directory at;
  const std::string real = at / u8"r\u00e9el.key", link = at / u8"link";
  secrets::make(real, bytes_of("old"));
  REQUIRE(make_link(at));
  CHECK_EQ(read_or_make(link), "old");
  secrets::replace(link, bytes_of("new"));
  CHECK_EQ(secrets::read(real)->content.text(), "new");
  CHECK(std::filesystem::is_symlink(at.path / "link"));
  CHECK(refusal_of([&] { secrets::make(link, bytes_of("x")); }) == error::already_there);
  REQUIRE(std::filesystem::remove(at.path / L"r\u00e9el.key"));
  CHECK(refusal_of([&] { (void)read_or_make(link); }) == error::cannot_read);
  CHECK_EQ(at.files(), 1u);
  secrets::replace(link, bytes_of("again")); // as on Linux: the file that it leads to
  CHECK_EQ(secrets::read(real)->content.text(), "again");
  CHECK(std::filesystem::is_symlink(at.path / "link"));
  // Each folder on the way counts: whoever may write in one chooses where the rest leads.
  REQUIRE(std::filesystem::create_directory(at.path / "open"));
  REQUIRE(::CreateSymbolicLinkW((at.path / "open" / "second").c_str(), L"..\\link", 2) != 0);
  REQUIRE(::CreateSymbolicLinkW((at.path / "first").c_str(), L"open\\second", 2) != 0);
  CHECK_EQ(read_or_make(at / u8"first"), "again");
  REQUIRE(set_rights(at, L"open", L"D:P(A;OICI;FA;;;OW)(A;;0x40;;;BU)"));
  CHECK(refusal_of([&] { (void)read_or_make(at / u8"first"); }) == error::folder_is_open);
}

namespace {

// Makes the file or folder at `path` what the bytes say (REPARSE_DATA_BUFFER).
bool set_reparse(const std::filesystem::path& path, std::span<std::byte> all) {
  const HANDLE file =
      ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (file == INVALID_HANDLE_VALUE)
    return false;
  DWORD none = 0;
  const bool done = ::DeviceIoControl(file, FSCTL_SET_REPARSE_POINT, all.data(),
                                      static_cast<DWORD>(all.size()), nullptr, 0, &none, nullptr);
  (void)::CloseHandle(file);
  return done;
}

// What Windows keeps of a link.
std::vector<std::byte> reparse_of(const wchar_t* path) {
  std::vector<std::byte> all(MAXIMUM_REPARSE_DATA_BUFFER_SIZE);
  const HANDLE file =
      ::CreateFileW(path, FILE_READ_ATTRIBUTES, 7, nullptr, OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  DWORD size = 0;
  if (file == INVALID_HANDLE_VALUE ||
      ::DeviceIoControl(file, FSCTL_GET_REPARSE_POINT, nullptr, 0, all.data(),
                        static_cast<DWORD>(all.size()), &size, nullptr) == 0)
    size = 0;
  (void)::CloseHandle(file);
  all.resize(size);
  return all;
}

// The bytes of a symbolic link, with the target's name behind the one for people.
std::vector<std::byte> symbolic(std::wstring_view to, DWORD flags) {
  const std::wstring names = L"shown" + std::wstring(to);
  const auto size = static_cast<WORD>(names.size() * 2);
  std::vector<std::byte> all(20u + size);
  const DWORD tag = IO_REPARSE_TAG_SYMLINK;
  const std::array<WORD, 6> numbers{static_cast<WORD>(size + 12),     0, 10,
                                    static_cast<WORD>(to.size() * 2), 0, 10};
  std::memcpy(all.data(), &tag, sizeof tag);
  std::memcpy(all.data() + 4, numbers.data(), sizeof numbers);
  std::memcpy(all.data() + 16, &flags, sizeof flags);
  std::memcpy(all.data() + 20, names.data(), size);
  return all;
}

// Makes `link` a second name of the folder `to`: a junction, for which no right is needed.
bool join(const std::filesystem::path& link, const std::filesystem::path& to) {
  if (!std::filesystem::create_directory(link))
    return false;
  const std::wstring name = L"\\??\\" + to.wstring();
  const auto size = static_cast<WORD>(name.size() * sizeof(wchar_t));
  // The tag, the size of what is behind it, then where two names lie, and the names, each with its
  // end.
  std::vector<std::byte> all(16 + size + 2 * sizeof(wchar_t));
  const DWORD tag = IO_REPARSE_TAG_MOUNT_POINT;
  const std::array<WORD, 6> numbers{static_cast<WORD>(all.size() - 8),         0, 0, size,
                                    static_cast<WORD>(size + sizeof(wchar_t)), 0};
  std::memcpy(all.data(), &tag, sizeof tag);
  std::memcpy(all.data() + 4, numbers.data(), sizeof numbers);
  std::memcpy(all.data() + 16, name.data(), size);
  return set_reparse(link, all);
}

} // namespace

TEST_CASE("secrets windows: a link that Linux made is refused, and is not said to be nothing") {
  const directory at;
  const std::string link = at / u8"link", strange = at / u8"strange";
  secrets::make(at / u8"real", bytes_of("real"));
  // As `ln -s real link` makes it under WSL: the tag, a size, a version, and the name in UTF-8.
  constexpr DWORD made_by_linux = 0xA000'001D;
  std::array<std::byte, 16> all{};
  const std::array<DWORD, 3> front{made_by_linux, 8, 2};
  std::memcpy(all.data(), front.data(), sizeof front);
  std::memcpy(all.data() + 12, "real", 4);
  std::ofstream(at.path / "link").flush();
  REQUIRE(set_reparse(at.path / "link", all));
  CHECK(refusal_of([&] { (void)secrets::read(link); }) == error::cannot_read);
  CHECK(refusal_of([&] { (void)read_or_make(link); }) == error::cannot_read);
  CHECK(refusal_of([&] { secrets::replace(link, bytes_of("x")); }) == error::cannot_write);
  CHECK(refusal_of([&] { secrets::replace(link, bytes_of("x"), secrets::if_possible); }) ==
        error::cannot_write);
  CHECK(refusal_of([&] { (void)secrets::lock(link); }) == error::cannot_lock);
  CHECK(!reparse_of((at.path / "link").c_str()).empty()); // it is still there
  CHECK_EQ(secrets::read(at / u8"real")->content.text(), "real");
  // Another program's mark on a file, which is no link: it is that file.
  std::array<std::byte, 32> mark{};
  const std::array<DWORD, 3> its{0x0000'0ABC, 8, 0x1234'5678};
  std::memcpy(mark.data(), its.data(), sizeof its);
  std::ofstream(at.path / "strange").flush();
  REQUIRE(set_reparse(at.path / "strange", mark));
  CHECK(secrets::lock(strange).has_value());
  secrets::replace(strange, bytes_of("new"));
  CHECK_EQ(secrets::read(strange)->content.text(), "new");
}

TEST_CASE("secrets windows: where a symbolic link leads") {
  const auto target = [](std::span<const std::byte> bytes) {
    return secrets::link_target(bytes, L"C:\\in\\", L"C:").value_or(L"none");
  };
  // One that every Windows has.
  const auto windows_own = reparse_of(L"C:\\Users\\All Users");
  REQUIRE(!windows_own.empty());
  CHECK(target(windows_own) == L"C:\\ProgramData");
  CHECK(target(symbolic(L"a.key", 1)) == L"C:\\in\\a.key");
  CHECK(target(symbolic(L"..\\b\\a.key", 1)) == L"C:\\in\\..\\b\\a.key");
  CHECK(target(symbolic(L"\\b\\a.key", 1)) == L"C:\\b\\a.key");
  CHECK(target(symbolic(L"\\??\\D:\\a.key", 0)) == L"D:\\a.key");
  CHECK(target(symbolic(L"\\??\\UNC\\nas\\share\\a.key", 0)) == L"\\\\nas\\share\\a.key");
  CHECK(target(symbolic(L"\\??\\Volume{1}\\a.key", 0)) == L"\\\\?\\Volume{1}\\a.key");
  CHECK(target(symbolic(L"D:\\a.key", 0)) == L"none");
  // Bytes that are cut, or say that they are longer than they are.
  const auto whole = symbolic(L"a.key", 1);
  for (std::size_t size = 0; size < whole.size(); ++size) {
    const std::vector<std::byte> cut(whole.begin(),
                                     whole.begin() + static_cast<std::ptrdiff_t>(size));
    CHECK(target(cut) == L"none");
  }
  for (const auto& [at, value] : {std::pair{0, 0x03}, {8, 0x0b}, {9, 0xff}, {10, 0}, {10, 9}}) {
    auto wrong = whole;
    wrong[static_cast<std::size_t>(at)] = static_cast<std::byte>(value);
    CHECK(target(wrong) == L"none");
  }
}

TEST_CASE("secrets windows: a folder with a second name is one folder") {
  const directory at;
  REQUIRE(std::filesystem::create_directory(at.path / "real"));
  REQUIRE(join(at.path / "other", at.path / "real"));
  const std::string real = at / u8"real/a.key", other = at / u8"other/a.key";
  const std::string first = read_or_make(other);
  CHECK(read_or_make(real) == first);
  secrets::replace(other, bytes_of("new"));
  CHECK_EQ(secrets::read(real)->content.text(), "new");
  {
    const auto held = secrets::lock(other);
    CHECK(held.has_value());
    CHECK(!secrets::lock(real).has_value());
  }
  // Both have rights: whoever may change either one chooses which file is found.
  constexpr const wchar_t* open = L"D:P(A;OICI;FA;;;OW)(A;;0x40;;;BU)";
  REQUIRE(set_rights(at, L"real", open));
  CHECK(refusal_of([&] { (void)read_or_make(other); }) == error::folder_is_open);
  REQUIRE(set_rights(at, L"real", L"D:P(A;OICI;FA;;;OW)"));
  CHECK_EQ(read_or_make(other), "new");
  REQUIRE(set_rights(at, L"other", open));
  CHECK(refusal_of([&] { (void)read_or_make(other); }) == error::folder_is_open);
  CHECK_EQ(read_or_make(real), "new");
}

TEST_CASE("secrets windows: a folder's second name is no file, and one to nothing neither") {
  const directory at;
  REQUIRE(std::filesystem::create_directory(at.path / "real"));
  REQUIRE(join(at.path / "key", at.path / "real"));
  const auto refused = [&] {
    CHECK(refusal_of([&] { (void)read_or_make(at / u8"key"); }) == error::cannot_read);
    CHECK(refusal_of([&] { secrets::replace(at / u8"key", bytes_of("x")); }) ==
          error::cannot_write);
    CHECK(refusal_of([&] { secrets::make(at / u8"key", bytes_of("x")); }) == error::already_there);
  };
  refused();
  REQUIRE(std::filesystem::remove(at.path / "real"));
  refused();
  CHECK_EQ(at.files(), 1u);
  CHECK(!secrets::read(at / u8"key/a.key").has_value());
  CHECK(refusal_of([&] { (void)read_or_make(at / u8"key/a.key"); }) == error::cannot_write);
}

TEST_CASE("secrets windows: a folder where others may take the file away is refused") {
  const directory at;
  const std::string path = at / u8"in/a.key";
  REQUIRE(std::filesystem::create_directory(at.path / "in"));
  const std::string first = read_or_make(path);
  // 0x40: the right to delete what is in the folder; WD: to change the list.
  for (const wchar_t* const open :
       {L"D:P(A;OICI;FA;;;OW)(A;;0x40;;;BU)", L"D:P(A;OICI;FA;;;OW)(A;;WD;;;BU)"}) {
    REQUIRE(set_rights(at, L"in", open));
    CHECK(refusal_of([&] { (void)read_or_make(path); }) == error::folder_is_open);
    CHECK(refusal_of([&] { (void)read_or_make(at / u8"in/b.key"); }) == error::folder_is_open);
    CHECK(secrets::read(path)->others_can_write == known::yes);
  }
  // To list it and to add a file takes nothing away.
  REQUIRE(set_rights(at, L"in", L"D:P(A;OICI;FA;;;OW)(A;;0x120003;;;BU)"));
  CHECK(read_or_make(path) == first);
}

TEST_CASE("secrets windows: the longest names and paths are no trouble, and longer ones are told") {
  const directory at;
  const std::size_t folder = at.path.wstring().size() + 1;
  for (const std::size_t whole : {std::size_t{238}, std::size_t{239}, std::size_t{259}}) {
    const std::string path = at / std::u8string(whole - folder, u8'n');
    const std::string one = read_or_make(path);
    CHECK(read_or_make(path) == one);
  }
  CHECK_EQ(at.files(), 3u);
  for (const std::size_t size : {std::size_t{260} - folder, std::size_t{256}}) {
    const std::string path = at / std::u8string(size, u8'n');
    CHECK(refusal_of([&] { (void)read_or_make(path); }) == error::name_too_long);
    CHECK(refusal_of([&] { secrets::replace(path, bytes_of("x")); }) == error::name_too_long);
  }
  CHECK_EQ(at.files(), 3u);
}

TEST_CASE("secrets windows: what an ended program left is removed a minute later") {
  const directory at;
  const std::string path = at / u8"a.key";
  const std::string first = read_or_make(path);
  const auto leave = [&](const char* name, bool old) {
    std::ofstream(at.path / name) << "live";
    if (old)
      std::filesystem::last_write_time(
          at.path / name, std::filesystem::file_time_type::clock::now() - std::chrono::minutes(2));
  };
  leave("a.key.0123456789abcdef.new", true);
  leave("a.key.fedcba9876543210.new", false); // it may be another program's, made just now
  leave("a.key.mine.new", true);
  leave("b.key.0123456789abcdef.new", true);
  CHECK(read_or_make(path) == first);
  CHECK_EQ(at.files(), 4u);
  CHECK(!std::filesystem::exists(at.path / "a.key.0123456789abcdef.new"));
}

TEST_CASE("secrets windows: a program's place is in its user's folder, and is made") {
  const directory at;
  std::wstring before(32768, L'\0');
  before.resize(::GetEnvironmentVariableW(L"LOCALAPPDATA", before.data(), 32768));
  (void)::SetEnvironmentVariableW(L"LOCALAPPDATA", at.path.c_str());
  CHECK_EQ(secrets::path_for("T\xc3\xbcr", "garage.code"), at / u8"T\u00fcr" + "\\garage.code");
  (void)read_or_make(secrets::path_for("T\xc3\xbcr", "garage.code"));
  CHECK(std::filesystem::exists(at.path / L"T\u00fcr" / "garage.code"));
  (void)::SetEnvironmentVariableW(L"LOCALAPPDATA", (at.path / "no").c_str());
  CHECK(refusal_of([] { (void)secrets::path_for("a", "b"); }) == error::cannot_write);
  for (const wchar_t* const no : {L"relative", L"", L"C:x"}) {
    (void)::SetEnvironmentVariableW(L"LOCALAPPDATA", no);
    CHECK(refusal_of([] { (void)secrets::path_for("a", "b"); }) == error::no_place);
  }
  (void)::SetEnvironmentVariableW(L"LOCALAPPDATA", before.c_str());
}

TEST_CASE("secrets windows: one at a time has the lock, and it ends with it") {
  const directory at, elsewhere;
  const std::string path = at / u8"a.key";
  {
    const auto first = secrets::lock(path);
    CHECK(first.has_value());
    CHECK(!secrets::lock(path).has_value());
    CHECK(!secrets::lock(at / u8"b.key").has_value()); // one for all files of a folder
    CHECK(secrets::lock(elsewhere / u8"a.key").has_value());
  }
  {
    auto again = secrets::lock(path);
    REQUIRE(again.has_value());
    const auto moved = std::move(*again);
    again.reset();
    CHECK(!secrets::lock(path).has_value());
  }
  CHECK(secrets::lock(path).has_value());
  CHECK_EQ(at.files(), 1u); // the lock's own, which stays
}

TEST_CASE("secrets windows: the lock leaves the files beside it as they are") {
  const directory at;
  for (const char* const name : {"a.key", "a.key.lock"})
    std::ofstream(at.path / name) << "mine";
  {
    const auto held = secrets::lock(at / u8"a.key");
  }
  CHECK_EQ(at.files(), 3u);
  CHECK_EQ(std::filesystem::file_size(at.path / "a.key.lock"), 4u);
}

TEST_CASE("secrets windows: where there can be no lock, nobody is told that it is taken") {
  const directory at;
  CHECK(refusal_of([&] { (void)secrets::lock(at / u8"nowhere/a.key"); }) == error::cannot_lock);
  // A folder has the name of the lock's file, which Windows denies as it does where this program
  // may make none.
  std::filesystem::create_directory(at.path / ".vtr-secrets-lock");
  CHECK(refusal_of([&] { (void)secrets::lock(at / u8"a.key"); }) == error::cannot_lock);
}

namespace {

// This program again, as the one that asks: started with one of these words it does that and
// nothing else. The status says what became of it.
int asks(std::wstring_view what) {
  try {
    if (what == L"--asks-two") { // threads
      std::atomic<int> right = 0;
      {
        const auto ask = [&] {
          const auto words = secrets::ask_passphrase("Words: ");
          right += words.text() == "first" || words.text() == "second";
        };
        const std::jthread one(ask), other(ask);
      }
      return right == 2 ? 10 : 11;
    }
    if (what == L"--asks-new")
      return secrets::ask_new_passphrase("New: ").text() == "words" ? 10 : 11;
    const secrets::bytes words = secrets::ask_passphrase("Words: ");
    return words.text() == "gr\xc3\xbcn \xf0\x9f\x94\x91" ? 10 : 11;
  } catch (const failure& e) {
    return e.is(error::several_lines) ? 12 : e.is(error::no_answer) ? 13 : 14;
  }
}
const int asked = [] {
  const std::wstring_view line = ::GetCommandLineW();
  if (const std::size_t at = line.rfind(L"--asks"); at != line.npos) {
    const HANDLE keys = ::GetStdHandle(STD_INPUT_HANDLE);
    DWORD before = 0, after = 0;
    (void)::GetConsoleMode(keys, &before);
    const int became = asks(line.substr(at));
    (void)::GetConsoleMode(keys, &after);
    ::ExitProcess(before == after ? static_cast<UINT>(became) : 15u); // the next program's too
  }
  return 0;
}();

struct pipe {
  HANDLE read = nullptr, write = nullptr;
  pipe() { (void)::CreatePipe(&read, &write, nullptr, 0); }
  ~pipe() {
    close(read);
    close(write);
  }
  pipe(const pipe&) = delete;
  pipe& operator=(const pipe&) = delete;
  static void close(HANDLE& one) {
    if (one != nullptr)
      (void)::CloseHandle(std::exchange(one, nullptr));
  }
};

struct ended {
  DWORD status = 0;
  std::string screen;
};

// Runs this program with `what` at a console without a window, and types each part when the
// program has asked once more.
ended at_console(std::wstring what, const std::vector<std::string>& parts) {
  ended out;
  pipe keys, screen;
  HPCON console = nullptr;
  if (FAILED(::CreatePseudoConsole({80, 25}, keys.read, screen.write, 0, &console)))
    return out;
  pipe::close(keys.read);
  pipe::close(screen.write);
  SIZE_T size = 0;
  (void)::InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
  std::vector<std::byte> room(size);
  STARTUPINFOEXW start{};
  start.StartupInfo.cb = sizeof start;
  // Without this the child gets the handles that this test was started with.
  start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  start.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(room.data());
  (void)::InitializeProcThreadAttributeList(start.lpAttributeList, 1, 0, &size);
  (void)::UpdateProcThreadAttribute(start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                    console, sizeof console, nullptr, nullptr);
  std::array<wchar_t, 1024> self{};
  (void)::GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size()));
  std::wstring line = L"\"" + std::wstring(self.data()) + L"\" " + what;
  PROCESS_INFORMATION child{};
  const BOOL started =
      ::CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, EXTENDED_STARTUPINFO_PRESENT,
                       nullptr, nullptr, &start.StartupInfo, &child);
  std::atomic<int> asked_for = 0;
  std::string shown;
  std::jthread reader([&] {
    std::array<char, 512> some{};
    DWORD count = 0;
    std::size_t at = 0;
    while (::ReadFile(screen.read, some.data(), static_cast<DWORD>(some.size()), &count, nullptr) !=
               0 &&
           count != 0) {
      shown.append(some.data(), count);
      // Without the space behind it, which the console may show by moving on.
      for (const std::string_view question : {"Words:", "New:", "once more:"})
        for (std::size_t next = 0; (next = shown.find(question, next)) != shown.npos; ++next)
          if (next >= at) {
            at = next + question.size();
            ++asked_for;
          }
    }
  });
  if (started) {
    int typed = 0;
    for (std::string_view part : parts) {
      for (int i = 0; i < 1000 && asked_for.load() <= typed; ++i)
        ::Sleep(10);
      ++typed;
      // A '~' is a gap of 5 ms, as in a paste over a line that is not here.
      while (!part.empty()) {
        const std::string_view piece = part.substr(0, part.find('~'));
        DWORD done = 0;
        (void)::WriteFile(keys.write, piece.data(), static_cast<DWORD>(piece.size()), &done,
                          nullptr);
        part.remove_prefix(std::min(part.size(), piece.size() + 1));
        if (!part.empty())
          ::Sleep(5);
      }
    }
    if (::WaitForSingleObject(child.hProcess, 15'000) != WAIT_OBJECT_0)
      (void)::TerminateProcess(child.hProcess, 99);
    (void)::WaitForSingleObject(child.hProcess, INFINITE);
    (void)::GetExitCodeProcess(child.hProcess, &out.status);
    (void)::CloseHandle(child.hThread);
    (void)::CloseHandle(child.hProcess);
  }
  ::ClosePseudoConsole(console); // which ends the reader
  reader.join();
  ::DeleteProcThreadAttributeList(start.lpAttributeList);
  out.screen = std::move(shown);
  return out;
}

} // namespace

TEST_CASE("secrets windows: a passphrase is typed at the console and not shown") {
  CHECK_EQ(asked, 0);
  const ended all = at_console(L"--asks", {"gr\xc3\xbcnx\x7f \xf0\x9f\x94\x91\r"});
  CHECK_EQ(all.status, 10u);
  CHECK(all.screen.find("Words:") != std::string::npos);
  CHECK(all.screen.find("gr\xc3\xbc") == std::string::npos);
}

TEST_CASE("secrets windows: Ctrl-C ends the program, and several lines are no answer") {
  CHECK_EQ(at_console(L"--asks", {"half\x03"}).status, 0xc000013au); // STATUS_CONTROL_C_EXIT
  CHECK_EQ(at_console(L"--asks", {"one\rtwo\rthree\r"}).status, 12u);
  CHECK_EQ(at_console(L"--asks", {"one\r~two\r~three\r"}).status, 12u);
}

TEST_CASE("secrets windows: two threads ask one after the other, and nothing shows") {
  const ended all = at_console(L"--asks-two", {"first\r", "second\r"});
  CHECK_EQ(all.status, 10u);
  CHECK(all.screen.find("first") == std::string::npos);
  CHECK(all.screen.find("second") == std::string::npos);
}

TEST_CASE("secrets windows: a new passphrase is typed twice") {
  const ended all = at_console(L"--asks-new", {"slip\r", "words\r", "words\r", "words\r"});
  CHECK_EQ(all.status, 10u);
  CHECK(all.screen.find("not the same") != std::string::npos);
  CHECK(all.screen.find("slip") == std::string::npos);
}
