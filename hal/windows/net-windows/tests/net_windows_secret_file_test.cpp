// system_network's file for a secret: who can read it, that it is replaced whole, and what is
// said when it cannot be read or written.
#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vtr/net/system_network.hpp>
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

TEST_CASE("net windows secret file: a new one takes nobody's place") {
  const directory at;
  const std::string path = at / "house.key";
  CHECK(system_network::write_new_secret(path, bytes_of("first")));
  CHECK_EQ(read(path), "first");
  CHECK(!system_network::write_new_secret(path, bytes_of("second")));
  CHECK_EQ(read(path), "first");
  CHECK_EQ(at.files(), 1u);
  // Where the directory is missing there is no file, and none can be made.
  CHECK_EQ(read(at / "nowhere/a.key"), "none");
  CHECK_EQ(failure_of([&] {
             (void)system_network::write_new_secret(at / "nowhere/a.key", bytes_of("x"));
           }),
           "cannot write");
}

TEST_CASE("net windows secret file: what cannot be read or written is said") {
  const directory at;
  const std::string path = at / "house.key";
  CHECK_EQ(failure_of([&] { system_network::write_secret(at / "nowhere/a.key", bytes_of("x")); }),
           "cannot write");
  CHECK_EQ(failure_of([&] { system_network::write_secret("\xff\xfe", bytes_of("x")); }),
           "cannot write");
  std::filesystem::create_directory(at.path / "house.key");
  CHECK_EQ(failure_of([&] { (void)read(path); }), "cannot read");
  CHECK_EQ(failure_of([&] { system_network::write_secret(path, bytes_of("x")); }), "cannot write");
  CHECK_EQ(at.files(), 1u);
}
