// What each call says of a volume that is not mounted: invalid_argument, and never that a file is
// not there, nor what an earlier mount has left in the volume's memory. A program that did not look
// at mount()'s answer would believe either. The same table for FAT:
// libraries/storage/fat/tests/fat_unmounted_test.cpp.
#include "harness.hpp"

#include <string>
#include <utility>
#include <vector>
#include <vtr/exfat/check.hpp>

namespace {
using namespace vtr;
using namespace vtr::exfat::testing;

template <class T>
std::string said(const exfat::result<T>& got) {
  if (got)
    return "it worked";
  return got.error() == exfat::error::invalid_argument ? "" : exfat::describe(got.error());
}

// The calls that did not say invalid_argument, and what they said. `old`: a handle of the volume's
// last mount, if it had any.
std::string wrong_answers(fs<>& f, const exfat::file& old) {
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
  all.emplace_back("mkdir", said(f.mkdir("/b")));
  all.emplace_back("remove", said(f.remove("/a.txt")));
  all.emplace_back("rename", said(f.rename("/a.txt", "/b.txt")));
  for (const exfat::file& directory : {vol.root(), old}) {
    exfat::dir_cursor place = vol.list(directory);
    all.emplace_back("next", said(wait(on, vol.next(place))));
  }
  exfat::file file = old;
  file.root = false;
  file.attributes = 0;
  file.size = file.valid = 512;
  for (const std::uint64_t at : {0, 512}) {
    all.emplace_back("read", said(wait(on, vol.read(file, at, lease::borrow(bytes))).first));
    all.emplace_back("write", said(f.write(file, at, bytes)));
  }
  all.emplace_back("truncate", said(f.truncate(file, 0)));
  all.emplace_back("truncate to its size", said(f.truncate(file, 512)));
  all.emplace_back("free_bytes", said(wait(on, vol.free_bytes())));
  all.emplace_back("write_again", said(wait(on, vol.write_again(5))));
  all.emplace_back("sync", said(f.sync()));
  all.emplace_back("unmount", said(f.unmount()));
  all.emplace_back("check", said(wait(on, exfat::check(vol, std::span(bits)))));
  all.emplace_back("repair", said(wait(on, exfat::repair(vol, std::span(bits)))));
  std::string wrong;
  for (const auto& [call, what] : all)
    if (!what.empty())
      wrong += std::string(call) + ": " + what + "\n";
  return wrong;
}

} // namespace

TEST_CASE("exfat: every call on a volume that never mounted says invalid_argument") {
  disk d(small_blocks, false);
  fs<> f(d);
  CHECK_EQ(wrong_answers(f, {}), "");
}

TEST_CASE("exfat: a volume that is not mounted any more says so, and nothing from its memory") {
  disk d(small_blocks, false);
  REQUIRE(format(d));
  fs<> f(d);
  REQUIRE(f.mount());
  REQUIRE(f.put("/a.txt", pattern(1, 700)));
  REQUIRE(f.stat("/a.txt")); // its directory is in the cache now
  const exfat::file root = f.vol.root();
  REQUIRE(f.unmount());
  CHECK_EQ(wrong_answers(f, root), "");
  REQUIRE(f.mount({.read_only = true}));
  REQUIRE(f.stat("/a.txt"));
  f.vol.abandon();
  CHECK_EQ(wrong_answers(f, root), "");
  CHECK(!f.vol.needs_repair());
  // Mounts that begin well and fail: at the FAT, after the root was found, and at the start.
  for (const std::uint64_t lost :
       {std::uint64_t{f.vol.geometry().fat_offset},
        f.vol.geometry().cluster_sector(f.vol.geometry().root_cluster), std::uint64_t{0}}) {
    d.dev.fail_reads(lost, 1);
    REQUIRE(!f.mount({.read_only = true}));
    CHECK_EQ(wrong_answers(f, root), "");
  }
}

// A handle that a volume gave after a mount that failed is none of the next mount.
TEST_CASE("exfat: the root of a volume before its mount is not the root of a mounted one") {
  disk d(small_blocks, false);
  REQUIRE(format(d));
  fs<> f(d);
  const std::uint32_t fat = exfat::parse_boot_sector(d.media, 512, small_blocks)->fat_offset;
  d.dev.fail_reads(fat, 1);
  REQUIRE(!f.mount());
  exfat::dir_cursor place = f.vol.list(f.vol.root());
  d.dev.fail_reads(0, 0);
  REQUIRE(f.mount());
  REQUIRE(f.put("/a.txt", pattern(1, 700)));
  const auto first = wait(d.dev, f.vol.next(place));
  REQUIRE(!first); // not that the directory is empty
  CHECK(first.error() == exfat::error::invalid_argument);
  REQUIRE(f.unmount());
}
