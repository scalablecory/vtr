// The calls of <vtr/secrets/system.hpp> on Windows' own files, in a folder of this test's own, and
// at a console that shows nowhere. The steps between them are tested over made-up ones, in secrets'
// tests. What a full disk and one with FAT do is not tried here: neither can be made without
// changing the computer.
#include <array>
#include <atomic>
#include <cstddef>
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

TEST_CASE("secrets windows: one at a time has the lock, and it ends with it") {
  const directory at;
  const std::string path = at / u8"a.key";
  {
    const auto first = secrets::lock(path);
    CHECK(first.has_value());
    CHECK(!secrets::lock(path).has_value());
    CHECK(secrets::lock(at / u8"b.key").has_value());
  }
  {
    auto again = secrets::lock(path);
    REQUIRE(again.has_value());
    const auto moved = std::move(*again);
    again.reset();
    CHECK(!secrets::lock(path).has_value());
  }
  CHECK(secrets::lock(path).has_value());
  CHECK(secrets::lock(at / u8"nowhere/a.key").has_value());
  CHECK_EQ(at.files(), 0u);
}

namespace {

// This program again, as the one that asks: started with one of these words it does that and
// nothing else. The status says what became of it.
int asks(std::wstring_view what) {
  try {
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
  if (const std::size_t at = line.rfind(L"--asks"); at != line.npos)
    ::ExitProcess(static_cast<UINT>(asks(line.substr(at))));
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
    for (const std::string& part : parts) {
      for (int i = 0; i < 1000 && asked_for.load() <= typed; ++i)
        ::Sleep(10);
      ++typed;
      DWORD done = 0;
      (void)::WriteFile(keys.write, part.data(), static_cast<DWORD>(part.size()), &done, nullptr);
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
}

TEST_CASE("secrets windows: a new passphrase is typed twice") {
  const ended all = at_console(L"--asks-new", {"slip\r", "words\r", "words\r", "words\r"});
  CHECK_EQ(all.status, 10u);
  CHECK(all.screen.find("not the same") != std::string::npos);
  CHECK(all.screen.find("slip") == std::string::npos);
}
