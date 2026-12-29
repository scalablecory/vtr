// What each call says of a volume that is not mounted: invalid_argument, and never that a file is
// not there, nor what an earlier mount has left in the volume's memory. A program that did not look
// at mount()'s answer would believe either. The same table for exFAT:
// libraries/storage/exfat/tests/exfat_unmounted_test.cpp.
#include "harness.hpp"

#include <string>
#include <utility>
#include <vector>
#include <vtr/fat/check.hpp>

namespace {
using namespace vtr;
using namespace vtr::fat::testing;

template <class T>
std::string said(const fat::result<T>& got) {
  if (got)
    return "it worked";
  return got.error() == fat::error::invalid_argument ? "" : fat::describe(got.error());
}

// The calls that did not say invalid_argument, and what they said. `root`: a handle that the volume
// gives now; `old`: one of its last mount, if it had any.
std::string wrong_answers(fs<>& f, const fat::file& old) {
  device& on = f.drive.dev;
  auto& vol = f.vol;
  std::vector<std::pair<const char*, std::string>> all;
  std::vector<std::byte> bytes(512);
  std::vector<std::uint64_t> bits(1 << 16);
  all.emplace_back("open", said(f.open("/a.txt")));
  all.emplace_back("open the root", said(f.open("/")));
  all.emplace_back("open to make", said(f.create("/a.txt")));
  all.emplace_back("open_existing", said(wait(on, vol.open_existing("/a.txt"))));
  all.emplace_back("stat", said(f.stat("/a.txt")));
  all.emplace_back("create", said(wait(on, vol.create("/b.txt"))));
  all.emplace_back("mkdir", said(f.mkdir("/b")));
  all.emplace_back("remove", said(f.remove("/a.txt")));
  all.emplace_back("rename", said(f.rename("/a.txt", "/b.txt")));
  for (const fat::file& directory : {vol.root(), old}) {
    fat::dir_cursor place = vol.list(directory);
    all.emplace_back("next", said(wait(on, vol.next(place))));
  }
  fat::file file = old;
  file.root = false;
  file.attributes = 0;
  file.size = 512;
  for (const std::uint64_t at : {0, 512}) {
    all.emplace_back("read", said(wait(on, vol.read(file, at, lease::borrow(bytes))).first));
    all.emplace_back("write", said(f.write(file, at, bytes)));
  }
  all.emplace_back("truncate", said(f.truncate(file, 0)));
  all.emplace_back("truncate to its size", said(f.truncate(file, 512)));
  for (const std::uint32_t entry : {0u, 1u, 2u})
    all.emplace_back("fat_get", said(wait(on, vol.fat_get(entry))));
  all.emplace_back("free_bytes", said(wait(on, vol.free_bytes())));
  all.emplace_back("write_again", said(wait(on, vol.write_again(1 * 4 + 1))));
  all.emplace_back("sync", said(f.sync()));
  all.emplace_back("unmount", said(f.unmount()));
  all.emplace_back("check", said(wait(on, fat::check(vol, std::span(bits)))));
  all.emplace_back("repair", said(wait(on, fat::repair(vol, std::span(bits)))));
  std::string wrong;
  for (const auto& [call, what] : all)
    if (!what.empty())
      wrong += std::string(call) + ": " + what + "\n";
  return wrong;
}

} // namespace

TEST_CASE("fat: every call on a volume that never mounted says invalid_argument") {
  disk d(fat12_blocks, false);
  fs<> f(d);
  CHECK_EQ(wrong_answers(f, {}), "");
}

TEST_CASE("fat: a volume that is not mounted any more says so, and nothing from its memory") {
  for (const std::size_t blocks : {fat12_blocks, fat32_blocks}) {
    disk d(blocks, false);
    REQUIRE(format(d));
    fs<> f(d);
    REQUIRE(f.mount());
    REQUIRE(f.put("/a.txt", pattern(1, 700)));
    REQUIRE(f.stat("/a.txt")); // its directory is in the cache now
    const fat::file root = f.vol.root();
    REQUIRE(f.unmount());
    CHECK_EQ(wrong_answers(f, root), "");
    REQUIRE(f.mount({.read_only = true}));
    REQUIRE(f.stat("/a.txt"));
    f.vol.abandon();
    CHECK_EQ(wrong_answers(f, root), "");
    CHECK(!f.vol.needs_repair());
    // A mount that begins well and fails.
    d.dev.fail_reads(f.vol.geometry().reserved, 1);
    for (const bool read_only : {false, true}) {
      const auto mounted = f.mount({.read_only = read_only});
      if (mounted) // FAT12 needs its table for no mount, and FAT32 asks for a repair
        f.vol.abandon();
      CHECK_EQ(wrong_answers(f, root), "");
    }
    d.dev.fail_reads(0, 1);
    REQUIRE(!f.mount());
    CHECK_EQ(wrong_answers(f, root), "");
  }
}

// A handle that a volume gave before its mount is none of that mount.
TEST_CASE("fat: the root of a volume before its mount is not the root of a mounted one") {
  disk d(fat32_blocks, false);
  REQUIRE(format(d));
  fs<> f(d);
  const fat::file early = f.vol.root();
  fat::dir_cursor place = f.vol.list(early);
  REQUIRE(f.mount());
  REQUIRE(f.put("/a.txt", pattern(1, 700)));
  const auto first = wait(d.dev, f.vol.next(place));
  REQUIRE(!first); // not that the directory is empty
  CHECK(first.error() == fat::error::invalid_argument);
  REQUIRE(f.unmount());
}
