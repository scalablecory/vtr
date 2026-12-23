// Which disks hyperv_devices_demo may write to: testing/blank_disk.hpp, on the simulated
// storage controller.
#include "storvsc_fixture.hpp"
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vtr/hyperv/testing/blank_disk.hpp>

namespace {

namespace hv = vtr::hyperv;
using fixture = model::storvsc_fixture;
using model::scsi_disk;

constexpr std::uint8_t read_10 = 0x28, write_10 = 0x2a;
constexpr std::uint64_t kib = 1024;

template <class Disk>
vtr::task<void> looking(Disk& disk, vtr::lease scratch, bool& blank) {
  blank = co_await hv::testing::looks_blank(disk, std::move(scratch));
}

bool blank(fixture& f, std::size_t scratch = 64 * kib) {
  bool out = false;
  f.run_all(looking(*f.disk, f.data.take(scratch), out));
  CHECK_EQ(f.port.count(write_10), std::size_t{0});
  return out;
}

std::unique_ptr<fixture> disk_of(std::uint64_t bytes, std::uint32_t block_bytes = 512) {
  auto f = std::make_unique<fixture>(scsi_disk(bytes / block_bytes, block_bytes));
  REQUIRE(f->ready() == "ok");
  return f;
}

// Whether a disk of 2 MiB passes for blank with one byte on it.
bool blank_with_byte_at(std::uint64_t at, std::uint32_t block_bytes = 512) {
  const auto f = disk_of(2048 * kib, block_bytes);
  f->medium.stable[at] = std::byte{1};
  return blank(*f);
}

// The simulated disk, but that a read says it moved a block less than it was asked for.
template <class Awaiter>
struct short_read {
  Awaiter inner;
  std::size_t less;
  bool await_ready() { return inner.await_ready(); }
  auto await_suspend(std::coroutine_handle<> caller) { return inner.await_suspend(caller); }
  auto await_resume() {
    auto got = inner.await_resume();
    if (got.status)
      *got.status -= less;
    return got;
  }
};
struct short_reader {
  hv::storvsc_disk* disk;
  [[nodiscard]] vtr::io::block_geometry geometry() const noexcept { return disk->geometry(); }
  auto read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                   vtr::io::cancel_token token = {}) {
    using awaiter = decltype(disk->read_blocks(lba, count, std::move(buffer), token));
    return short_read<awaiter>{disk->read_blocks(lba, count, std::move(buffer), token),
                               geometry().block_size};
  }
  auto write_blocks(std::uint64_t lba, vtr::lease data, vtr::io::cancel_token token = {},
                    vtr::io::block_write option = vtr::io::block_write::none) noexcept {
    return disk->write_blocks(lba, std::move(data), token, option);
  }
  auto flush(vtr::io::cancel_token token = {}) noexcept { return disk->flush(token); }
};

} // namespace

TEST_CASE("a disk of zeros is blank, with blocks of 512 and of 4096 bytes") {
  CHECK(blank(*disk_of(2048 * kib)));
  CHECK(blank(*disk_of(2048 * kib, 4096)));
}
TEST_CASE("all of the first MiB and of the last 64 KiB is read, and no more") {
  const auto f = disk_of(2048 * kib);
  CHECK(blank(*f));
  CHECK_EQ(f->port.count(read_10), std::size_t{17}); // of 64 KiB each
}
TEST_CASE("a file system made on the whole disk is not blank, though its first KiB is zeros") {
  // ext4: the superblock at 1024, its magic number 56 bytes into it.
  for (const std::uint32_t block_bytes : {512u, 4096u}) {
    const auto f = disk_of(2048 * kib, block_bytes);
    f->medium.stable[1024 + 56] = std::byte{0x53};
    f->medium.stable[1024 + 57] = std::byte{0xef};
    CHECK(!blank(*f));
  }
}
TEST_CASE("a disk with data only at 64 KiB is not blank") {
  CHECK(!blank_with_byte_at(64 * kib));
  CHECK(!blank_with_byte_at(64 * kib, 4096));
}
TEST_CASE("a disk with data only in its last block is not blank") {
  CHECK(!blank_with_byte_at(2048 * kib - 1));
  CHECK(!blank_with_byte_at(2048 * kib - 512));
  CHECK(!blank_with_byte_at(2048 * kib - 1, 4096));
}
TEST_CASE("the first and the last byte of each part count") {
  CHECK(!blank_with_byte_at(0));
  CHECK(!blank_with_byte_at(1024 * kib - 1));
  CHECK(!blank_with_byte_at(1984 * kib));
}
TEST_CASE("data between the two parts is not seen") {
  CHECK(blank_with_byte_at(1024 * kib));
  CHECK(blank_with_byte_at(1984 * kib - 1));
}
TEST_CASE("a disk whose reads fail is not blank, whichever of them it is") {
  for (const int good : {0, 5, 16}) {
    const auto f = disk_of(2048 * kib);
    f->port.ending = [left = good](std::uint8_t operation, model::scsi_ending& ending) mutable {
      if (operation == read_10 && left-- == 0)
        ending = model::refused_with({3, 0x11, 0});
    };
    CHECK(!blank(*f));
    CHECK_EQ(f->port.count(read_10), static_cast<std::size_t>(good) + 1);
  }
}
TEST_CASE("a disk whose read comes short is not blank") {
  const auto f = disk_of(2048 * kib);
  short_reader disk{&*f->disk};
  bool out = true;
  f->run_all(looking(disk, f->data.take(64 * kib), out));
  CHECK(!out);
}
TEST_CASE("a disk too small for both parts is not blank, and is not read") {
  CHECK(blank(*disk_of(1088 * kib)));
  const auto f = disk_of(1088 * kib - 512);
  CHECK(!blank(*f));
  CHECK_EQ(f->port.count(read_10), std::size_t{0});
}
TEST_CASE("without room for a block nothing is blank") {
  CHECK(!blank(*disk_of(2048 * kib, 4096), 2048));
}
