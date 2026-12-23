// The card in the old form (legacy.hpp) under a FAT volume, on the simulated card: that the
// two fit together, and what the volume says when the card fails or is gone.
#include "fixture.hpp"

#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>
#include <vtr/sd/high_speed.hpp>
#include <vtr/sd/legacy.hpp>

#include <optional>
#include <vector>

using namespace vtr;
using namespace vtr::sd::tests;

namespace {

using old_card = sd::legacy::card<sd::testing::sim_host, exec::executor>;
using fast_card =
    io::legacy_block_device<sd::high_speed_card<sd::testing::sim_host, exec::executor>>;

// A card, and a FAT volume on it whose operations run to completion.
template <class Card>
struct card_volume {
  card_fixture<Card> on{{.blocks = 8192}};
  fat::volume<Card, 8> vol;
  alignas(64) std::byte cache[8 * 512];

  template <class T>
  static task<void> store(task<T> t, std::optional<T>& out) {
    out.emplace(co_await std::move(t));
  }
  template <class T>
  T wait(task<T> t) {
    std::optional<T> out;
    REQUIRE(on.run(store(std::move(t), out)));
    return std::move(*out);
  }
  void format() {
    alignas(64) std::byte scratch[4096];
    REQUIRE(wait(fat::format(on.card, scratch)));
  }
  fat::result<void> mount() { return wait(vol.mount(on.card, cache)); }
};

// Bytes no two sectors of which are alike, for a file longer than one request.
std::vector<std::byte> contents() {
  std::vector<std::byte> bytes(100'000);
  for (std::size_t i = 0; i < bytes.size(); ++i)
    bytes[i] = static_cast<std::byte>(i * 7 + (i >> 9));
  return bytes;
}

template <class Card>
void file_survives_a_remount() {
  card_volume<Card> v;
  REQUIRE(v.on.up);
  v.format();
  REQUIRE(v.mount());
  auto bytes = contents();
  auto f = v.wait(v.vol.open("/photo.raw", {.create = true}));
  REQUIRE(f);
  lease data = lease::borrow(bytes);
  data.commit(static_cast<std::uint32_t>(bytes.size()));
  const auto wrote = v.wait(v.vol.write(*f, 0, std::move(data)));
  REQUIRE(wrote.first);
  REQUIRE(v.wait(v.vol.unmount()));

  REQUIRE(v.mount());
  auto again = v.wait(v.vol.open("/photo.raw", {.write = false}));
  REQUIRE(again);
  std::vector<std::byte> back(bytes.size());
  const auto read = v.wait(v.vol.read(*again, 0, lease::borrow(back)));
  REQUIRE(read.first);
  CHECK_EQ(*read.first, bytes.size());
  CHECK(back == contents());
  std::vector<std::uint64_t> bits(fat::check_bitmap_words(v.vol.geometry()));
  const auto report = v.wait(fat::check(v.vol, std::span(bits)));
  REQUIRE(report);
  CHECK(report->clean());
}

} // namespace

TEST_CASE("sd: a FAT volume on the card keeps a file over a remount") {
  file_survives_a_remount<old_card>();
}
TEST_CASE("sd high speed: a FAT volume on the card keeps a file over a remount") {
  file_survives_a_remount<fast_card>();
}

TEST_CASE("sd: a FAT volume whose card is gone fails as io, and again after it") {
  card_volume<old_card> v;
  REQUIRE(v.on.up);
  v.format();
  REQUIRE(v.mount());
  v.on.sc.removed = true;
  for (int i = 0; i < 2; ++i) {
    const auto f = v.wait(v.vol.open("/photo.raw", {.create = true}));
    REQUIRE(!f);
    CHECK(f.error() == fat::error::io);
  }
}

TEST_CASE("sd: the card in the old form returns its failure and the borrowed buffer") {
  card_volume<old_card> v;
  REQUIRE(v.on.up);
  std::byte block[512];
  v.on.sc.removed = true;
  io::completion<std::size_t> got{std::size_t{0}, {}};
  const auto read = [](old_card& card, lease into, io::completion<std::size_t>& out) -> task<void> {
    out = co_await card.read_blocks(0, 1, std::move(into));
  };
  REQUIRE(v.on.run(read(v.on.card, lease::borrow(block), got)));
  REQUIRE(!got.status);
  CHECK(got.status.error() == io::error::timed_out); // the card answers nothing
  CHECK(got.buffer.spare().data() == block);
  CHECK_EQ(got.buffer.spare().size(), sizeof block);
}
