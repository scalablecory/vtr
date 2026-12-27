// Opening, making and growing a file: its name in each form, what becomes of it, and what a
// refusal says.
#include "ioring_fixtures.hpp"

#include <cwchar>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>

#define NOMINMAX
#include <Windows.h>

using namespace vtr;
using namespace vtr::ioring::testing;
using ioring::block_file;
namespace fs = std::filesystem;

namespace {

// A folder of the test's own, empty, in the user's temporary one. Goes with what is in it.
struct own_folder {
  fs::path path =
      fs::temp_directory_path() / ("vtr-ioring-open-" + std::to_string(::GetCurrentProcessId()));
  own_folder() {
    fs::remove_all(path);
    fs::create_directory(path);
  }
  own_folder(const own_folder&) = delete;
  own_folder& operator=(const own_folder&) = delete;
  ~own_folder() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
  // A file of `bytes` letters.
  fs::path file(const wchar_t* name, std::size_t bytes) const {
    std::ofstream(path / name, std::ios::binary) << std::string(bytes, 'a');
    return path / name;
  }
};

struct opener : own_folder {
  iocp::port events;
  ioring::ring files{events};
  fixed_buffer_pool<4096, 2> pool;

  // The first byte of a block; -1 when it was not read.
  int first_byte(block_file& f, std::uint64_t block) {
    int byte = -1;
    const auto look = [](block_file& from, std::uint64_t at, lease to, int* out) -> task<void> {
      try {
        const auto got = co_await from.read_blocks(at, 1, std::move(to));
        if (got.status)
          *out = static_cast<int>(got.buffer.bytes()[0]);
      } catch (const failure&) {
      }
    };
    REQUIRE(drive(events, look(f, block, pool.try_acquire(), &byte)));
    return byte;
  }
};

// What a call threw.
struct refusal {
  thrown kind = thrown::none;
  io::error code{};
  std::string text;
  bool is_too = false; // e.is(the library's own code) as well
};
refusal refused(ioring::error own, const std::function<void()>& call) {
  refusal out;
  try {
    call();
  } catch (const failure& e) {
    out = {kind_of(e), e.code(), e.what(), e.is(own)};
  }
  return out;
}
// Whether `r` is `own`, thrown as `kind` with `code` and a text that has `words`.
bool says(const refusal& r, thrown kind, io::error code, const char* words) {
  if (r.is_too && r.kind == kind && r.code == code && r.text.find(words) != std::string::npos)
    return true;
  std::fprintf(stderr, "  it said: %s\n", r.text.c_str());
  return false;
}

// A handle that closes itself.
struct held {
  HANDLE file;
  held(const fs::path& path, DWORD shared)
      : file(::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, shared, nullptr,
                           OPEN_EXISTING, 0, nullptr)) {
    REQUIRE(file != INVALID_HANDLE_VALUE);
  }
  held(const held&) = delete;
  held& operator=(const held&) = delete;
  ~held() { ::CloseHandle(file); }
};

// Takes every permission from a file until it goes: a list of them that is there and empty.
// Then everybody has them all, or the folder could not be removed.
struct forbidden {
  const fs::path& path;
  explicit forbidden(const fs::path& of) : path(of) {
    ACL empty;
    REQUIRE(::InitializeAcl(&empty, sizeof empty, ACL_REVISION) != 0);
    REQUIRE(allow(&empty));
  }
  forbidden(const forbidden&) = delete;
  forbidden& operator=(const forbidden&) = delete;
  ~forbidden() { allow(nullptr); }
  bool allow(ACL* list) const {
    SECURITY_DESCRIPTOR who;
    return ::InitializeSecurityDescriptor(&who, SECURITY_DESCRIPTOR_REVISION) != 0 &&
           ::SetSecurityDescriptorDacl(&who, TRUE, list, FALSE) != 0 &&
           ::SetFileSecurityW(path.c_str(), DACL_SECURITY_INFORMATION, &who) != 0;
  }
};

// More than the disk has, and less than NTFS counts.
constexpr std::uint64_t too_many = (std::uint64_t{15} << 40) / 4096;

} // namespace

TEST_CASE("ioring open: a file's name is a path, wide text or UTF-8, with letters of any "
          "language") {
  opener o;
  const fs::path path = o.file(L"p\u00e4ge \u65e5\u672c \U0001f600.bin", 4096);
  const std::u8string narrow = path.u8string();
  const std::string utf8(narrow.begin(), narrow.end());
  block_file files[] = {
      block_file::open(o.files, path),         block_file::open(o.files, path.wstring()),
      block_file::open(o.files, path.c_str()), block_file::open(o.files, utf8),
      block_file::open(o.files, utf8.c_str()), block_file::open(o.files, std::string_view(utf8))};
  for (block_file& f : files) {
    CHECK_EQ(f.geometry().block_count, 8u);
    CHECK_EQ(o.first_byte(f, 0), int('a'));
  }
}

TEST_CASE("ioring open: a name with a NUL inside or that is no UTF-8 is refused, and does not "
          "name another file") {
  opener o;
  const std::wstring path = o.file(L"short", 4096).wstring();
  const std::string utf8 = o.path.string() + "\\short";
  const auto invalid = [&](const std::function<void()>& call) {
    const refusal r = refused(ioring::error::not_found, call);
    return r.kind == thrown::invalid_argument && r.code == io::error::invalid_argument;
  };
  CHECK(invalid([&] { block_file::open(o.files, path + std::wstring(L"\0er", 3)); }));
  CHECK(invalid([&] { block_file::open(o.files, utf8 + std::string("\0er", 3)); }));
  CHECK(invalid([&] { block_file::open(o.files, utf8 + "\xff"); }));
  CHECK(invalid([&] { block_file::open(o.files, path + L"?"); }));
}

TEST_CASE("ioring open: a refusal says whether the file is missing, in use, a folder, forbidden "
          "or too small") {
  opener o;
  using enum ioring::error;
  const auto open = [&](const fs::path& path, ioring::error own) {
    return refused(own, [&] { block_file::open(o.files, path); });
  };
  const fs::path missing[] = {o.path / "none", o.path / "none" / "none", ""};
  for (const fs::path& path : missing)
    CHECK(says(open(path, not_found), thrown::state_conflict, io::error::not_found, "no such"));

  const fs::path used = o.file(L"used", 4096);
  {
    const held by_another(used, 0);
    CHECK(says(open(used, in_use), thrown::state_conflict, io::error::io_failure, "another"));
  }
  CHECK_EQ(block_file::open(o.files, used).geometry().block_count, 8u);

  CHECK(says(open(o.path, directory), thrown::invalid_argument, io::error::unsupported, "folder"));

  {
    const forbidden for_everybody(used);
    CHECK(says(open(used, not_allowed), thrown::io_failure, io::error::io_failure, "permission"));
  }

  CHECK(says(open(o.file(L"small", 511), too_small), thrown::invalid_argument,
             io::error::invalid_argument, "smaller"));
}

TEST_CASE("ioring open: a file marked read-only opens for reading alone") {
  opener o;
  const fs::path path = o.file(L"marked", 4096);
  REQUIRE(::SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY) != 0);
  const refusal r = refused(ioring::error::not_allowed, [&] { block_file::open(o.files, path); });
  CHECK(r.kind == thrown::state_conflict);
  CHECK(r.code == io::error::read_only);
  auto f = block_file::open(o.files, path, {.read_only = true});
  CHECK_EQ(o.first_byte(f, 7), int('a'));
  ::SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
}

TEST_CASE("ioring create: makes a file of that many blocks, which read as 0 and are written") {
  opener o;
  for (const bool direct : {false, true}) {
    const fs::path path = o.path / (direct ? "direct" : "cached");
    auto f =
        block_file::create(o.files, path, {.blocks = 256, .block_size = 4096, .direct = direct});
    CHECK_EQ(f.geometry().block_count, 256u);
    CHECK_EQ(f.geometry().native_fua, direct);
    CHECK_EQ(fs::file_size(path), 256u * 4096u);
    alignas(4096) std::byte memory[buffer_pool::memory_required(4096, 1)];
    buffer_pool pool{memory, 4096, 1};
    ending e;
    REQUIRE(drive(o.events, read_into(f, 255, pool.try_acquire(), &e)));
    CHECK(e.status && *e.status == 4096u);
    lease page = pool.try_acquire();
    std::memset(page.append(4096).data(), 'b', 4096);
    REQUIRE(drive(o.events, write_from(f, 0, std::move(page), &e)));
    CHECK(e.status && *e.status == 4096u);
  }
  auto f = block_file::open(o.files, o.path / "cached", {.block_size = 4096});
  CHECK_EQ(o.first_byte(f, 0), int('b'));
  CHECK_EQ(o.first_byte(f, 255), 0);
}

TEST_CASE("ioring create: a file that is there is refused and stays, or is opened with "
          "or_open and grows") {
  opener o;
  using enum ioring::error;
  const fs::path path = o.file(L"there", 1024);
  CHECK(says(refused(exists, [&] { block_file::create(o.files, path, {.blocks = 8}); }),
             thrown::state_conflict, io::error::exists, "already"));
  CHECK_EQ(fs::file_size(path), 1024u);
  {
    auto f = block_file::create(o.files, path, {.blocks = 1, .or_open = true});
    CHECK_EQ(f.geometry().block_count, 2u); // never cut
    CHECK_EQ(fs::file_size(path), 1024u);
  }
  auto f = block_file::create(o.files, path, {.blocks = 8, .or_open = true});
  CHECK_EQ(f.geometry().block_count, 8u);
  CHECK_EQ(fs::file_size(path), 4096u);
  CHECK_EQ(o.first_byte(f, 0), int('a'));
  CHECK_EQ(o.first_byte(f, 7), 0);
  // And makes one that is not there.
  auto other = block_file::create(o.files, o.path / "new", {.blocks = 8, .or_open = true});
  CHECK_EQ(other.geometry().block_count, 8u);
}

TEST_CASE("ioring create: what cannot be made leaves no file, and an existing one as it was") {
  opener here;
  using enum ioring::error;
  const fs::path path = here.path / "none";
  const auto create = [&](const ioring::create_options& options) {
    return refused(not_found, [&] { block_file::create(here.files, path, options); });
  };
  const ioring::create_options bad[] = {{},
                                        {.blocks = std::uint64_t{1} << 55},
                                        {.blocks = 8, .block_size = 768},
                                        {.blocks = 8, .max_transfer_blocks = 0}};
  for (const auto& options : bad) {
    const refusal r = create(options);
    CHECK(r.kind == thrown::invalid_argument);
    CHECK(r.code == io::error::invalid_argument);
    CHECK(!fs::exists(path));
  }
  for (const bool or_open : {false, true}) {
    const refusal full = create({.blocks = too_many, .block_size = 4096, .or_open = or_open});
    CHECK(full.kind == thrown::out_of_space);
    CHECK(full.code == io::error::no_space);
    CHECK(!fs::exists(path));
  }
  const fs::path there = here.file(L"there", 4096);
  const refusal no_size =
      refused(not_found, [&] { block_file::create(here.files, there, {.or_open = true}); });
  CHECK(no_size.kind == thrown::invalid_argument);
  const refusal full = refused(not_found, [&] {
    block_file::create(here.files, there,
                       {.blocks = too_many, .block_size = 4096, .or_open = true});
  });
  CHECK(full.kind == thrown::out_of_space);
  CHECK(fs::exists(there) && fs::file_size(there) == 4096u);
  // An empty one was not made here either.
  const fs::path empty = here.file(L"empty", 0);
  CHECK(refused(not_found, [&] {
          block_file::create(here.files, empty,
                             {.blocks = too_many, .block_size = 4096, .or_open = true});
        }).kind == thrown::out_of_space);
  CHECK(fs::exists(empty));
}

TEST_CASE("ioring create: a missing folder and a folder in the file's place are told") {
  opener o;
  using enum ioring::error;
  const auto create = [&](const fs::path& path, ioring::error own, bool or_open) {
    return refused(own,
                   [&] { block_file::create(o.files, path, {.blocks = 8, .or_open = or_open}); });
  };
  for (const bool or_open : {false, true}) {
    CHECK(says(create(o.path / "none" / "file", not_found, or_open), thrown::state_conflict,
               io::error::not_found, "no such"));
    CHECK(says(create(o.path, directory, or_open), thrown::invalid_argument, io::error::unsupported,
               "folder"));
  }
}

TEST_CASE("ioring grow: new blocks can be reached and read as 0, and the old ones stay") {
  opener o;
  const fs::path path = o.file(L"log", 4096);
  auto f = block_file::open(o.files, path);
  f.grow(8); // as long as it is
  CHECK_EQ(fs::file_size(path), 4096u);
  f.grow(16);
  CHECK_EQ(f.geometry().block_count, 16u);
  CHECK_EQ(fs::file_size(path), 8192u);
  CHECK_EQ(o.first_byte(f, 7), int('a'));
  CHECK_EQ(o.first_byte(f, 15), 0);
  // Another program made it longer meanwhile: nothing of that is cut off.
  o.file(L"log", 65536);
  f.grow(32);
  CHECK_EQ(f.geometry().block_count, 32u);
  CHECK_EQ(fs::file_size(path), 65536u);
}

TEST_CASE("ioring grow: fewer blocks, a full disk, a file for reading and a closed one are "
          "refused, and the file stays as it was") {
  opener o;
  const fs::path path = o.file(L"log", 8192);
  auto f = block_file::open(o.files, path, {.block_size = 4096});
  const auto grow = [&](std::uint64_t blocks) {
    return refused(ioring::error::not_found, [&] { f.grow(blocks); });
  };
  const auto is = [](const refusal& r, thrown kind, io::error code) {
    return r.kind == kind && r.code == code;
  };
  CHECK(is(grow(1), thrown::invalid_argument, io::error::invalid_argument));
  CHECK(is(grow(~std::uint64_t{0}), thrown::invalid_argument, io::error::invalid_argument));
  CHECK(is(grow(too_many), thrown::out_of_space, io::error::no_space));
  CHECK_EQ(f.geometry().block_count, 2u);
  CHECK_EQ(fs::file_size(path), 8192u);
  f.close();
  CHECK(is(grow(3), thrown::state_conflict, io::error::closed));
  f = block_file::open(o.files, path, {.block_size = 4096, .read_only = true});
  CHECK(is(grow(3), thrown::state_conflict, io::error::read_only));
  CHECK_EQ(fs::file_size(path), 8192u);
}
