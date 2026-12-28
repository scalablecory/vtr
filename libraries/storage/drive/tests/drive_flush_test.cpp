// drive: a flush that failed, and what the disk shows and no longer has. The change that comes next
// on the same drive must not rest on it, whatever was called between the two, and a power cut while
// it is put right must cost nothing that was safe.
#include "erase_kit.hpp"
#include "kit.hpp"

#include <array>

using namespace drive_tests;

namespace {

constexpr std::string_view settings = "/a long name for settings.txt", photo = "/photo.jpg";
constexpr std::string_view had = "20 degrees\n";
std::string picture() { return std::string(5000, 'p'); }

// The changes of a card whose directory takes several sectors, so that a file's old name, its new
// one and the one beside it are not written together.
enum class changing : unsigned { append, keep, remove, count };
std::vector<std::byte> numbered(std::uint32_t volume) {
  card one(4096);
  bare_volume v(one);
  kit::system::format_options how{.label = "OTHER"};
#if defined(DRIVE_TESTS_EXFAT)
  how.serial = volume;
#else
  how.volume_id = volume;
#endif
  REQUIRE(run(v.dev, kit::system::format(v.blocks, v.memory, how)).value->has_value());
  REQUIRE(v.mount());
  v.put(ours, "one\n");
  v.put(photo, picture());
  v.put(settings, had);
  for (unsigned number = 0; number < 12; ++number)
    v.put("/a file with a name of its own " + std::to_string(number), "x");
  REQUIRE(v.unmount());
  return v.bytes;
}
const std::vector<std::byte>& with_many_names() {
  static const std::vector<std::byte> bytes = numbered(1);
  return bytes;
}
constexpr std::size_t names = 15;

template <class Slot>
struct user {
  explicit user(card& one) : on(in, {.ours = ours}) { in.put(one); }
  Slot in;
  kit::drive<Slot> on;

  std::string make(changing what) {
    switch (what) {
    case changing::append: // into clusters that the file does not have yet
      return run(in, on.append(settings, std::string(9000, 'y'))).text;
    case changing::keep:
      return run(in, on.keep(settings, "21 degrees\n")).text;
    default:
      return run(in, on.remove(settings)).text;
    }
  }
  // Every request from number `at` on fails, until the call is over. False: the change was made and
  // safe before that one.
  bool breaks_off(changing what, unsigned at) {
    in.fail_at = at;
    in.fail_count = 1000;
    const bool is_made = make(what).empty();
    in.fail_at = 0;
    CHECK((is_made || in.failed));
    return !is_made;
  }
};
std::string as_made(changing what) {
  return what == changing::append ? std::string(had) + std::string(9000, 'y')
         : what == changing::keep ? "21 degrees\n"
                                  : "(none)";
}

// The card after a power cut, when the change was made and the drive closed.
void check_is_safe(card& one, changing what) {
  one.dev.power_cut(block::lose_every_unflushed_write);
  one.dev.power_on();
  CHECK(loaded(one, settings) == as_made(what));
  CHECK(loaded(one, photo) == picture());
  bare_volume v(one);
  REQUIRE(v.mount(true));
  CHECK_EQ(v.faults(), 0u);
  CHECK_EQ(v.names().size(), what == changing::remove ? names - 1 : names);
}

// What a program does between a change that failed and the next one.
enum class between : unsigned {
  nothing,
  load,
  load_that_fails,
  open_to_read,
  open_from_copies,
  refused_erase,
  count
};
template <class User>
void go_on(User& r, between what) {
  std::vector<char> memory(20'000);
  const auto reads = [&] { return run(r.in, r.on.load(photo, std::span(memory))).ok(); };
  const unsigned written = r.in.writes;
  switch (what) {
  case between::nothing:
  case between::count:
    return;
  case between::load:
    CHECK(reads());
    break;
  case between::load_that_fails:
    r.in.flushes_fail = true;
    (void)reads();
    r.in.flushes_fail = false;
    break;
  case between::open_to_read:
    CHECK(run(r.in, r.on.open({.read_only = true})).ok());
    CHECK(reads());
    CHECK(run(r.in, r.on.close()).ok());
    break;
  case between::open_from_copies:
    CHECK(run(r.in, r.on.open_from_copies()).ok());
    CHECK(run(r.in, r.on.close()).ok());
    break;
  case between::refused_erase:
    CHECK(run(r.in, r.on.erase_partition({})).is(drive_error::no_such_partition));
    break;
  }
  CHECK_EQ(r.in.writes, written); // none of them is a call that writes
}

} // namespace

TEST_CASE("what a failed flush lost of a name or a table is written again") {
  for (unsigned what = 0; what < static_cast<unsigned>(changing::count); ++what)
    for (const std::uint64_t seed : {1, 2, 3, 4, 5, 6})
      for (unsigned at = 1;; ++at) {
        card one(with_many_names(), {.seed = seed});
        user<counting_slot> r(one);
        REQUIRE(run(r.in, r.on.open()).ok());
        r.in.fail_at = at;
        CHECK(r.make(static_cast<changing>(what)).empty());
        if (!r.in.failed) {
          CHECK(at > 4);
          break;
        }
        REQUIRE(run(r.in, r.on.close()).ok());
        check_is_safe(one, static_cast<changing>(what));
      }
}

// The next call finds the card as it shows itself, which is not what it holds.
TEST_CASE("a change after one that threw does not rest on what the disk has lost") {
  for (const changing change : {changing::keep, changing::remove})
    for (unsigned then = 0; then < static_cast<unsigned>(between::count); ++then)
      for (const std::uint64_t seed : {1, 2, 3, 4, 5, 6})
        for (unsigned at = 1;; ++at) {
          card one(with_many_names(), {.seed = seed});
          user<counting_slot> r(one);
          REQUIRE(run(r.in, r.on.open()).ok());
          if (!r.breaks_off(change, at)) {
            CHECK(at > 4);
            break;
          }
          go_on(r, static_cast<between>(then));
          REQUIRE(r.make(change).empty());
          REQUIRE(run(r.in, r.on.close()).ok());
          check_is_safe(one, change);
        }
}

TEST_CASE("a cut while lost sectors are written again takes nothing that was safe") {
  unsigned cuts = 0;
  for (unsigned what = 0; what < static_cast<unsigned>(changing::count); ++what)
    for (std::uint64_t seed = 1; seed <= 8; ++seed)
      for (unsigned at = 1, goes_on = 1; goes_on != 0; ++at)
        for (unsigned cut = 1; cut <= 6 && goes_on != 0; ++cut) {
          card one(with_many_names(), {.seed = seed});
          std::vector<block::block_health> health(4096);
          one.dev.torn_blocks_fail(health);
          {
            user<counting_slot> r(one);
            goes_on = r.breaks_off(static_cast<changing>(what), at);
            if (goes_on == 0)
              break;
            one.dev.cut_power_after_writes(cut, {.seed = seed * 1000 + at * 10 + cut});
            (void)r.make(static_cast<changing>(what));
          }
          if (one.dev.powered())
            break;
          one.dev.power_on();
          ++cuts;
          // What has no copy: on exFAT all but the first blocks, on FAT the first block and the
          // directories.
          const auto lost = [&](std::uint64_t lba) {
            return health[lba] == block::block_health::unreadable;
          };
          std::uint64_t alone = 0;
#if !defined(DRIVE_TESTS_EXFAT)
          const auto shape = fat::parse_boot_sector(one.block(0), 512, 4096).value();
          for (std::uint32_t lba = shape.reserved; lba < shape.reserved + shape.fat_sectors; ++lba)
            CHECK((!lost(lba) || !lost(lba + shape.fat_sectors)));
          alone = shape.root_start;
#endif
          bool is_gone = lost(0); // which has the mark of a FAT12 volume
          for (std::uint64_t lba = alone; lba < health.size(); ++lba)
            is_gone = is_gone || lost(lba);
          user<counting_slot> after(one);
          if (const auto mended = run(after.in, after.on.repair());
              mended.is(drive_error::first_block_lost))
            CHECK(run(after.in, after.on.repair_from_copies()).ok());
          const std::string now = loaded(one, photo);
          CHECK((now == picture() || (is_gone && now.size() != picture().size())));
        }
  CHECK(cuts > 500);
}

TEST_CASE("the next card gets nothing of what the last one lost") {
  const auto next_card = []<class Slot>(Slot&, bool counts) {
    unsigned tried = 0;
    for (unsigned at = 1;; ++at, ++tried) {
      card one(with_many_names()), next(with_many_names()), control(with_many_names());
      user<Slot> r(one), other(control);
      REQUIRE(run(r.in, r.on.open()).ok());
      if (!r.breaks_off(changing::append, at))
        break;
      r.in.put(next);
      if constexpr (requires { r.in.finds; })
        ++r.in.finds;
      go_on(r, between::load);
      REQUIRE(run(r.in, r.on.append(ours, "two\n")).ok());
      REQUIRE(run(other.in, other.on.append(ours, "two\n")).ok());
      CHECK(next.bytes() == control.bytes());
      CHECK_EQ(next.dev.stats().writes, control.dev.stats().writes);
    }
    CHECK(tried > (counts ? 8u : 4u));
  };
  slot plain;
  counting_slot with_number;
  next_card(plain, false);
  next_card(with_number, true);
}

// A device without a number cannot say whether the card is the same: README, "After a call that
// threw because the disk failed".
TEST_CASE("a device that cannot tell its cards apart gets nothing written again") {
  for (unsigned at = 1;; ++at) {
    card one(with_many_names());
    user<slot> r(one);
    REQUIRE(run(r.in, r.on.open()).ok());
    if (!r.breaks_off(changing::remove, at)) {
      CHECK(at > 4);
      break;
    }
    card control(one.bytes());
    user<slot> other(control);
    const unsigned written = r.in.writes;
    CHECK(run(r.in, r.on.append(ours, "two\n")).ok());
    CHECK(run(other.in, other.on.append(ours, "two\n")).ok());
    CHECK_EQ(r.in.writes - written, other.in.writes);
  }
}

// The device is the same and so is the card, but somebody has written another volume to it.
TEST_CASE("a volume that somebody else made meanwhile gets nothing written again") {
  const std::vector<std::byte> theirs = numbered(77);
  for (unsigned at = 1;; ++at) {
    card one(with_many_names()), next(theirs), control(theirs);
    user<counting_slot> r(one), other(control);
    REQUIRE(run(r.in, r.on.open()).ok());
    if (!r.breaks_off(changing::append, at)) {
      CHECK(at > 8);
      break;
    }
    r.in.swap_unnoticed(next);
    CHECK(run(r.in, r.on.append(ours, "two\n")).ok());
    CHECK(run(other.in, other.on.append(ours, "two\n")).ok());
    CHECK(next.bytes() == control.bytes());
    CHECK_EQ(next.dev.stats().writes, control.dev.stats().writes);
  }
}
