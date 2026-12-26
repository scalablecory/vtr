// The card in the old form (legacy.hpp) under a FAT volume, on the simulated card: that the
// two fit together, and what the volume says and writes when the card fails, is gone, or is
// another one.
#include "fixture.hpp"

#include <vtr/fat/check.hpp>
#include <vtr/fat/drive.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>
#include <vtr/sd/high_speed.hpp>
#include <vtr/sd/legacy.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

using namespace vtr;
using namespace vtr::sd::tests;

namespace {

using old_card = sd::legacy::card<sd::testing::sim_host, exec::executor>;
using fast_card =
    io::legacy_block_device<sd::high_speed_card<sd::testing::sim_host, exec::executor>>;

// A card, and a FAT volume on it whose operations run to completion.
template <class Card, class Host = sd::testing::sim_host>
struct card_volume {
  card_fixture<Card, Host> on{{.blocks = 8192}};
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

using lock_slot = sd::obeys_lock<sd::testing::sim_host>;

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

// A locked card in a slot that obeys the switch: a volume on it is only read, and so is the
// card. Unlocked and opened again it takes writes.
template <template <class, class> class Card>
void locked_card_is_not_written() {
  card_volume<io::legacy_block_device<Card<lock_slot, exec::executor>>, lock_slot> v;
  REQUIRE(v.on.up);
  v.format();
  const auto writes = [&] {
    return v.on.count(sd::cmd::write_block) + v.on.count(sd::cmd::write_multiple_block);
  };
  const std::size_t before = writes();
  v.on.host.locked = true;
  CHECK(v.on.card.geometry().read_only);
  REQUIRE(v.mount());
  const auto refused = v.wait(v.vol.open("/new.txt", {.create = true}));
  REQUIRE(!refused);
  CHECK(refused.error() == fat::error::read_only);
  REQUIRE(v.wait(v.vol.unmount()));
  CHECK_EQ(writes(), before);

  v.on.host.locked = false;
  REQUIRE(v.mount());
  CHECK(v.wait(v.vol.open("/new.txt", {.create = true})).has_value());
  CHECK(writes() > before);
}

// Every byte of the card.
template <class Card>
std::span<std::byte> bytes_of(card_fixture<Card>& on) {
  return {on.sc.block(0).data(), static_cast<std::size_t>(on.sc.o_.blocks * 512)};
}

template <class Card, std::size_t N>
fat::result<void> put_file(card_volume<Card>& v, fat::volume<Card, 8>& vol, const char* path,
                           const char (&text)[N]) {
  auto f = v.wait(vol.open(path, {.create = true}));
  REQUIRE(f);
  std::array<std::byte, N> bytes;
  std::memcpy(bytes.data(), text, N);
  lease data = lease::borrow(bytes);
  data.commit(N);
  REQUIRE(v.wait(vol.write(*f, 0, std::move(data))).first);
  return v.wait(vol.sync());
}

template <class Card, std::size_t N>
void check_file(card_volume<Card>& v, const char* path, const char (&text)[N]) {
  auto f = v.wait(v.vol.open(path, {.write = false}));
  REQUIRE(f);
  std::array<std::byte, N> back{};
  const auto read = v.wait(v.vol.read(*f, 0, lease::borrow(back)));
  REQUIRE(read.first);
  CHECK_EQ(*read.first, N);
  CHECK(std::memcmp(back.data(), text, N) == 0);
}

// The other card, opened and mounted: its files, and nothing the cache memory still holds.
template <class Card>
void check_other_card(card_volume<Card>& v) {
  REQUIRE(v.on.init().has_value());
  REQUIRE(v.mount());
  check_file(v, "/theirs.txt", "their bytes");
  const auto ours = v.wait(v.vol.open("/ours.txt", {.write = false}));
  REQUIRE(!ours);
  CHECK(ours.error() == fat::error::not_found);
  REQUIRE(put_file(v, v.vol, "/more.txt", "more bytes"));
  std::vector<std::uint64_t> bits(fat::check_bitmap_words(v.vol.geometry()));
  const auto report = v.wait(fat::check(v.vol, std::span(bits)));
  REQUIRE(report);
  CHECK(report->clean());
  REQUIRE(v.wait(v.vol.unmount()));
}

// The card is taken out after the first of the writes of a sync: `another` card is put in, or
// the same one again.
template <class Card>
void taken_out_within_a_sync(bool another) {
  std::vector<std::byte> second; // the other card, with a volume of its own
  if (another) {
    card_volume<Card> v;
    REQUIRE(v.on.up);
    v.format();
    REQUIRE(v.mount());
    REQUIRE(put_file(v, v.vol, "/theirs.txt", "their bytes"));
    REQUIRE(v.wait(v.vol.unmount()));
    second.assign(bytes_of(v.on).begin(), bytes_of(v.on).end());
  }
  card_volume<Card> rig;
  auto& card = rig.on.sc;
  REQUIRE(rig.on.up);
  rig.format();
  std::optional<fat::volume<Card, 8>> first(std::in_place);
  REQUIRE(rig.wait(first->mount(rig.on.card, rig.cache)));
  REQUIRE(put_file(rig, *first, "/ours.txt", "older"));

  bool out = false;
  const unsigned before = card.blocks_written;
  rig.on.each_pass = [&] {
    if (out || card.blocks_written == before || card.state() != sd::card_state::tran)
      return;
    out = true;
    if (another) {
      std::ranges::copy(second, bytes_of(rig.on).begin());
      card.o_.serial ^= 1;
    }
    card.power_cycle();
  };
  const auto synced = put_file(rig, *first, "/ours.txt", "newer bytes");
  rig.on.each_pass = nullptr;
  REQUIRE(out);
  CHECK_EQ(card.blocks_written, before + 1); // and the sync had more to write
  REQUIRE(!synced);
  CHECK(synced.error() == fat::error::io);

  if (!another) {
    CHECK(rig.wait(first->sync()));
    REQUIRE(rig.wait(first->unmount()));
    REQUIRE(rig.mount());
    check_file(rig, "/ours.txt", "newer bytes");
    return;
  }
  for (int i = 0; i < 2; ++i) {
    const auto again = rig.wait(first->sync());
    REQUIRE(!again);
    CHECK(again.error() == fat::error::io);
    const auto ended = rig.wait(first->unmount());
    REQUIRE(!ended);
    CHECK(ended.error() == fat::error::io);
  }
  first.reset(); // with its dirty sectors
  CHECK(std::ranges::equal(second, bytes_of(rig.on)));
  check_other_card(rig);
}

} // namespace

TEST_CASE("sd exchange: a volume with unwritten sectors writes none of them to another card") {
  taken_out_within_a_sync<old_card>(true);
  taken_out_within_a_sync<fast_card>(true);
}
TEST_CASE("sd exchange: the same card reset within a sync takes the rest of it at the next") {
  taken_out_within_a_sync<old_card>(false);
  taken_out_within_a_sync<fast_card>(false);
}

TEST_CASE("sd: a FAT volume on the card keeps a file over a remount") {
  file_survives_a_remount<old_card>();
}
TEST_CASE("sd high speed: a FAT volume on the card keeps a file over a remount") {
  file_survives_a_remount<fast_card>();
}

// A drive over a card that nobody has looked at yet: it has to look by itself.
template <class Card>
task<void> keep_a_line(Card& card, std::array<char, 32>& memory, std::string_view& found) {
  fat::drive drive(card);
  co_await drive.erase_and_format();
  co_await drive.append("/log.txt", "7:00,4\n");
  const std::optional<std::string_view> all = co_await drive.load("/log.txt", memory);
  found = all.value_or("");
}
template <class Card>
void a_drive_finds_the_card() {
  card_fixture<Card> on({.blocks = 8192}, false);
  std::array<char, 32> memory;
  std::string_view found;
  REQUIRE(on.run(keep_a_line(on.card, memory, found)));
  CHECK(found == "7:00,4\n");
}
TEST_CASE("sd: a drive looks for the card by itself") {
  a_drive_finds_the_card<sd::card<sd::testing::sim_host, exec::executor>>();
}
TEST_CASE("sd high speed: a drive looks for the card by itself") {
  a_drive_finds_the_card<sd::high_speed_card<sd::testing::sim_host, exec::executor>>();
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

// fat::drive's changed() over the card itself, and a drive held open over an exchange.
template <class Card>
void drive_greets_the_next_card() {
  card_fixture<Card> on{{.blocks = 8192}, false};
  fat::drive drive(on.card, {.ours = "/log.txt"});
  const auto wait = [&]<class T>(task<T> work) {
    std::optional<T> out;
    REQUIRE(on.run(card_volume<Card>::store(std::move(work), out)));
    return std::move(*out);
  };
  CHECK(wait(drive.changed({})));
  CHECK_EQ(on.sc.commands, 0u); // the wire told it, and not the card
  REQUIRE(on.run(drive.erase_and_format()));
  REQUIRE(on.run(drive.open()));
  REQUIRE(on.run(drive.append("/log.txt", "one\n")));

  on.sc.o_.serial ^= 1; // a copy of the card, by another maker's number
  on.sc.power_cycle();
  on.host.inserted = 2;
  CHECK(wait(drive.changed({})));
  std::array<char, 16> memory;
  const auto text = wait(drive.load("/log.txt", std::span<char>(memory)));
  CHECK(text == "one\n");
  CHECK(drive.is_open());
  CHECK_EQ(on.sc.violations.size(), 1u); // the first command to a card that was never met
  on.sc.violations.clear();
}

TEST_CASE("sd: a drive tells the card that is put in, and is held open over the exchange") {
  drive_greets_the_next_card<sd::card<sd::testing::sim_host, exec::executor>>();
}
TEST_CASE("sd high speed: a drive tells the card that is put in, and is held open over it") {
  drive_greets_the_next_card<sd::high_speed_card<sd::testing::sim_host, exec::executor>>();
}

TEST_CASE("sd: a locked card in a slot that obeys the switch is only read") {
  locked_card_is_not_written<sd::card>();
}
TEST_CASE("sd high speed: a locked card in a slot that obeys the switch is only read") {
  locked_card_is_not_written<sd::high_speed_card>();
}

TEST_CASE(
    "sd: a write to a locked card throws read_only, if the slot was said to obey the switch") {
  card_fixture<sd::card<lock_slot, exec::executor>, lock_slot> obeys;
  card_fixture<sd::card<sd::testing::sim_host, exec::executor>> plain;
  REQUIRE(obeys.up && plain.up);
  obeys.host.locked = plain.host.locked = true;
  CHECK(plain.write(3, 1, 0x5a).status.has_value());
  CHECK(obeys.write(3, 1, 0x5a).status.error() == io::error::read_only);
  CHECK(last_thrown == thrown::state_conflict);
  CHECK_EQ(obeys.count(sd::cmd::write_block), 0u);
  CHECK(obeys.read(3).status.has_value());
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
