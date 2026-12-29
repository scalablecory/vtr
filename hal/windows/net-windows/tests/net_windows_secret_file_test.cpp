// system_network's file for a secret: who can read it, that it is replaced whole, and what is
// said when it cannot be read or written.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/net/system_network.hpp>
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
using net::secret_file_error;
using net::system_network;

namespace {

// A directory of this test's own, which goes with it. Its name is no ASCII.
struct directory {
  std::filesystem::path path = std::filesystem::temp_directory_path() /
                               (L"vtr-schl\u00fcssel-" + std::to_wstring(::GetCurrentProcessId()));
  directory() { std::filesystem::create_directory(path); }
  ~directory() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
  directory(const directory&) = delete;
  directory& operator=(const directory&) = delete;
  [[nodiscard]] std::string operator/(std::string_view name) const {
    const std::u8string text = (path / name).u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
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

std::string read(const std::string& path) {
  std::string out(64, '\0');
  const auto found = system_network::read_secret(path, std::as_writable_bytes(std::span(out)));
  if (!found)
    return "none";
  out.resize(found->size);
  return out;
}
template <class Call>
std::string failure_of(Call call) {
  try {
    call();
  } catch (const vtr::io_failure& e) {
    return e.is(secret_file_error::cannot_read)    ? "cannot read"
           : e.is(secret_file_error::cannot_write) ? "cannot write"
           : e.is(secret_file_error::no_file)      ? "no file"
                                                   : "?";
  }
  return "none";
}

// The file's list of who may do what, as Windows writes it.
std::wstring rule_of(const std::filesystem::path& file) {
  PSECURITY_DESCRIPTOR all = nullptr;
  LPWSTR text = nullptr;
  std::wstring out;
  if (::GetNamedSecurityInfoW(file.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                              nullptr, nullptr, nullptr, &all) == ERROR_SUCCESS &&
      ::ConvertSecurityDescriptorToStringSecurityDescriptorW(
          all, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, nullptr) != 0)
    out = text;
  (void)::LocalFree(text);
  (void)::LocalFree(all);
  return out;
}

// Gives the file or folder this list of rights, in Windows' own notation.
bool set_rule(const std::filesystem::path& file, const wchar_t* rule) {
  PSECURITY_DESCRIPTOR all = nullptr;
  if (::ConvertStringSecurityDescriptorToSecurityDescriptorW(rule, SDDL_REVISION_1, &all,
                                                             nullptr) == 0)
    return false;
  const bool done = ::SetFileSecurityW(file.c_str(), DACL_SECURITY_INFORMATION, all) != 0;
  (void)::LocalFree(all);
  return done;
}

net::secret_file looked_at(const std::string& path) {
  std::vector<std::byte> room(64);
  const auto found = system_network::read_secret(path, room);
  return found ? *found : net::secret_file{};
}

// The lines, and each of them as a person types it at the command prompt: its status.
std::vector<std::string> lines_of(std::string_view text) {
  std::vector<std::string> out(1);
  for (const char c : text)
    if (c == '\n')
      out.emplace_back();
    else
      out.back() += c;
  return out;
}
int typed(const std::string& line) {
  std::wstring all(line.size(), L'\0');
  all.resize(static_cast<std::size_t>(
      ::MultiByteToWideChar(CP_UTF8, 0, line.data(), static_cast<int>(line.size()), all.data(),
                            static_cast<int>(all.size()))));
  return ::_wsystem((all + L" >nul 2>&1").c_str());
}

// What Windows calls the account that some services run as: two words in most languages.
std::string local_service() {
  alignas(SID) std::byte number[SECURITY_MAX_SID_SIZE];
  DWORD size = sizeof number, name_size = 256, domain_size = 256;
  char name[256], domain[256];
  SID_NAME_USE kind{};
  if (::CreateWellKnownSid(WinLocalServiceSid, nullptr, number, &size) == 0 ||
      ::LookupAccountSidA(nullptr, number, name, &name_size, domain, &domain_size, &kind) == 0)
    return {};
  return std::string(domain) + "\\" + name;
}

} // namespace

TEST_CASE("net windows secret file: written, read and replaced, for its user alone") {
  const directory at;
  const std::string path = at / "house.key";
  CHECK_EQ(read(path), "none");
  system_network::write_secret(path, bytes_of("first"));
  CHECK_EQ(read(path), "first");
  system_network::write_secret(path, bytes_of("second"));
  CHECK_EQ(read(path), "second");
  CHECK_EQ(at.files(), 1u);
  // Nothing from the directory above, and three who may: the system, the administrators and a
  // person, who is not everybody (WD) nor all users (BU, AU).
  const std::wstring rule = rule_of(at.path / "house.key");
  CHECK(rule.starts_with(L"D:P"));
  std::size_t who = 0;
  for (const wchar_t c : rule)
    who += c == L'(';
  CHECK_EQ(who, 3u);
  for (const wchar_t* all : {L";;;WD)", L";;;BU)", L";;;AU)"})
    CHECK(rule.find(all) == std::wstring::npos);
}

TEST_CASE("net windows secret file: whether others can open it is said, and what is typed helps") {
  const directory at;
  const std::string path = at / "the house.key";
  const std::filesystem::path file = at.path / "the house.key";
  system_network::write_secret(path, bytes_of("mine"));
  CHECK(!looked_at(path).others_can_read);
  CHECK_EQ(looked_at(path).mend, "");
  // A folder whose new files all users of the computer (BU) can read. OW: the owner's rights.
  REQUIRE(set_rule(at.path, L"D:P(A;OICI;FA;;;OW)(A;OICI;FR;;;BU)"));
  struct one_case {
    const wchar_t* rule; // of the file; null for what the folder gives a new one
    bool read, write;
  };
  for (const one_case& one : {
           one_case{nullptr, true, false},
           one_case{L"D:P(A;;FA;;;OW)(A;;FR;;;WD)", true, false}, // everybody, by name
           one_case{L"D:P(A;;FA;;;OW)(A;;FW;;;WD)", false, true},
           one_case{L"D:P(A;;FA;;;OW)(A;;FA;;;BU)", true, true},
       }) {
    std::filesystem::remove(file);
    std::ofstream(file) << "mine";
    REQUIRE(one.rule == nullptr || set_rule(file, one.rule));
    const net::secret_file found = looked_at(path);
    CHECK_EQ(found.others_can_read, one.read);
    CHECK_EQ(found.others_can_write, one.write);
    const auto lines = lines_of(found.mend);
    REQUIRE(lines.size() == 3u);
    CHECK_EQ(lines[0], "To take that away, type:");
    CHECK_EQ(typed(lines[1]), 0);
    CHECK_EQ(typed(lines[2]), 0);
    CHECK_EQ(read(path), "mine");
    const net::secret_file after = looked_at(path);
    CHECK(!after.others_can_read && !after.others_can_write);
    CHECK_EQ(after.mend, "");
  }
}

TEST_CASE("net windows secret file: a user's name with a space in it is typed as it is told") {
  const directory at;
  const std::string path = at / "the house.key";
  const std::filesystem::path file = at.path / "the house.key";
  std::ofstream(file) << "mine";
  REQUIRE(set_rule(file, L"D:P(A;;FA;;;OW)(A;;FR;;;WD)"));
  const auto lines = lines_of(looked_at(path).mend);
  REQUIRE(lines.size() == 3u);
  // This test makes no user: another account's name stands in the place of this one's.
  const std::string other = local_service();
  if (other.find(' ') == other.npos)
    SKIP("no account of this Windows has a name of two words");
  const std::size_t begin = lines[2].rfind(" \"") + 2, end = lines[2].rfind(":F\"");
  REQUIRE(begin < end && end != std::string::npos);
  CHECK(lines[2].substr(begin, end - begin).find('\\') != std::string::npos); // PC\User
  CHECK_EQ(typed(lines[1]), 0);
  CHECK_EQ(typed(lines[2].substr(0, begin) + other + lines[2].substr(end)), 0);
  const std::wstring rule = rule_of(file);
  CHECK(rule.find(L"(A;;FA;;;LS)") != std::wstring::npos);
  CHECK_EQ(std::ranges::count(rule, L'('), 1); // nobody else
  CHECK(set_rule(file, L"D:P(A;;FA;;;OW)"));   // or it could not be removed
}

TEST_CASE("net windows secret file: a folder where others may write is not said of the file") {
  const directory at;
  const std::string path = at / "house.key";
  system_network::write_secret(path, bytes_of("mine"));
  REQUIRE(set_rule(at.path, L"D:P(A;OICI;FA;;;OW)(A;;FA;;;BU)"));
  const net::secret_file found = looked_at(path);
  CHECK(!found.others_can_read && !found.others_can_write);
  CHECK_EQ(found.mend, "");
}

TEST_CASE("net windows secret file: threads that write it at once each write it whole") {
  const directory at;
  const std::string path = at / "house.key";
  std::atomic<int> failed = 0, torn = 0;
  {
    std::vector<std::jthread> writers;
    for (const char each : {'a', 'b', 'c', 'd'})
      writers.emplace_back([&, each] {
        const std::string text(50, each);
        for (int i = 0; i < 25; ++i) {
          failed +=
              failure_of([&] { system_network::write_secret(path, bytes_of(text)); }) != "none";
          const std::string found = read(path);
          torn += found.size() != text.size() || found.find_first_not_of(found[0]) != found.npos;
        }
      });
  }
  CHECK_EQ(failed.load(), 0);
  CHECK_EQ(torn.load(), 0);
  CHECK_EQ(at.files(), 1u);
}

TEST_CASE("net windows secret file: one at a time has the lock") {
  const directory at;
  const std::string path = at / "house.key";
  {
    auto first = system_network::lock_secret(path);
    REQUIRE(first.has_value());
    CHECK(!system_network::lock_secret(path).has_value());
    CHECK(!system_network::lock_secret(at / "other.key").has_value()); // one for the folder
    CHECK(!secrets::lock(path).has_value()); // and for programs with that library
    const auto moved = std::move(*first);
    first.reset();
    CHECK(!system_network::lock_secret(path).has_value());
    system_network::write_secret(path, bytes_of("x")); // which asks for none
  }
  CHECK_EQ(at.files(), 2u); // its own file stays
  CHECK(system_network::lock_secret(path).has_value());
  {
    const auto theirs = secrets::lock(path);
    REQUIRE(theirs.has_value());
    CHECK(!system_network::lock_secret(path).has_value());
  }
  // It is no hindrance where there is no such directory.
  CHECK_EQ(read(at / "nowhere/a.key"), "none");
  CHECK(system_network::lock_secret(at / "nowhere/a.key").has_value());
}

TEST_CASE("net windows secret file: what cannot be read or written is said") {
  const directory at;
  const std::string path = at / "house.key";
  CHECK_EQ(failure_of([&] { system_network::write_secret(at / "nowhere/a.key", bytes_of("x")); }),
           "cannot write");
  CHECK_EQ(failure_of([&] { system_network::write_secret("\xff\xfe", bytes_of("x")); }),
           "cannot write");
  std::filesystem::create_directory(at.path / "house.key");
  CHECK_EQ(failure_of([&] { (void)read(path); }), "no file");
  CHECK_EQ(failure_of([&] { system_network::write_secret(path, bytes_of("x")); }), "cannot write");
  CHECK_EQ(at.files(), 1u);
}
