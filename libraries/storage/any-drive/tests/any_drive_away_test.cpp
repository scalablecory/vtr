// any-drive: an SD card that goes to a PC and comes back while the drive is held open, in a slot
// with a wire that tells of cards and in one without. The PC's files are there afterwards, and so
// is every line that a call said was safe.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/any_drive/any_drive.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

struct nothing {};
template <class T>
struct outcome {
  std::optional<std::conditional_t<std::is_void_v<T>, nothing, T>> value{};
  std::string text{};
  bool done = false, was_away = false, is_io_failure = false;
  [[nodiscard]] bool ok() const noexcept { return done && value.has_value(); }
};
template <class T>
task<void> watch(task<T> work, outcome<T>& out) {
  try {
    if constexpr (std::is_void_v<T>) {
      co_await std::move(work);
      out.value.emplace();
    } else {
      out.value.emplace(co_await std::move(work));
    }
  } catch (const vtr::failure& e) {
    out.text = e.what();
    out.was_away = e.is(drive::error::was_away);
    out.is_io_failure = dynamic_cast<const io_failure*>(&e) != nullptr;
  }
  out.done = true;
}

using contents = std::vector<std::byte>;
constexpr std::uint64_t blocks = 8192;
constexpr std::string_view log_path = "/log.csv";
constexpr std::string_view note = "a note that a person typed\n";
const std::string photo(5000, 'p');

// A PC with the card in it: a program of its own on the card's bytes.
struct desk {
  explicit desk(contents& card) : media(&card) {}
  contents* media;
  contents log = contents(1u << 20);
  block::memory_device<> dev{{.volatile_cache = false}, *media, {}, log};
  any_drive<block::memory_device<>> on{dev};
  template <class T>
  outcome<T> run(task<T> work) {
    outcome<T> out;
    REQUIRE(start_detached(watch(std::move(work), out)));
    while (!out.done && dev.poll()) {
    }
    REQUIRE(out.done);
    return out;
  }
  std::string text(std::string_view path) {
    std::vector<char> memory(100'000);
    const auto got = run(on.load(path, std::span<char>(memory)));
    return !got.ok() ? got.text : *got.value ? std::string(**got.value) : "(none)";
  }
  void add_photos() {
    for (const char* name : {"/PHOTO1.JPG", "/PHOTO2.JPG", "/a letter to somebody.txt"})
      REQUIRE(run(on.append(name, photo)).ok());
  }
  bool has_photos() {
    return text("/PHOTO1.JPG") == photo && text("/PHOTO2.JPG") == photo &&
           text("/a letter to somebody.txt") == photo;
  }
};

contents fresh(bool exfat) {
  contents card(blocks * 512);
  desk shop{card};
  if (exfat) {
    exfat::drive<block::memory_device<>> make(shop.dev);
    REQUIRE(shop.run(make.erase_and_format()).ok());
  } else {
    REQUIRE(shop.run(shop.on.erase_and_format()).ok());
  }
  return card;
}

// The wire of a slot: there is none; it tells each card; or it is tied to ground, says that a card
// is in at all times, and the board does not know that it is so.
enum class slot_kind : unsigned { no_wire, wire, tied };
constexpr slot_kind all_slots[] = {slot_kind::no_wire, slot_kind::wire, slot_kind::tied};

// The slot with a card in it, and a drive for the card.
struct rig {
  rig(const contents& start, slot_kind wire) : says_so(wire == slot_kind::wire) {
    put(start);
    if (wire == slot_kind::no_wire)
      host.inserted.reset();
  }
  bool says_so;
  sd::testing::sim_card inside{{.blocks = blocks}};
  sd::testing::sim_host host{inside};
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor loop{time::clock_ref(clock)};
  sd::card<sd::testing::sim_host, exec::executor> card{host, loop};
  any_drive<decltype(card)> on{card, {.ours = log_path}};
  std::function<void()> each_pass;

  contents bytes() {
    const auto first = inside.block(0);
    return {first.data(), first.data() + blocks * 512};
  }
  void put(const contents& card_bytes) { std::ranges::copy(card_bytes, inside.block(0).data()); }
  // The card is taken out, `work`ed on, and put in again before anybody asks for it.
  template <class Work>
  void at_the_pc(Work work) {
    contents taken = bytes();
    desk pc{taken};
    work(pc);
    put(taken);
    inside.power_cycle();
    if (says_so)
      ++*host.inserted;
  }
  template <class T>
  outcome<T> run(task<T> work) {
    outcome<T> out;
    REQUIRE(start_detached(watch(std::move(work), out)));
    while (!out.done) {
      if (each_pass)
        each_pass();
      bool any = loop.fire_timers() > 0;
      any |= loop.run_ready(1) > 0;
      any |= host.poll();
      if (!any && !out.done)
        world.wait(loop.next_timer());
    }
    return out;
  }
  std::string text(std::string_view path) {
    std::array<char, 1000> memory;
    const auto got = run(on.load(path, std::span<char>(memory)));
    return !got.ok() ? got.text : *got.value ? std::string(**got.value) : "(none)";
  }
};

} // namespace

TEST_CASE("a card that was at a PC keeps what the PC wrote, and the next call goes on with it") {
  for (const bool exfat : {false, true})
    for (const slot_kind wire : all_slots)
      for (const bool keeps : {false, true}) {
        rig r(fresh(exfat), wire);
        REQUIRE(r.run(r.on.open()).ok());
        REQUIRE(r.run(r.on.append(log_path, "one\n")).ok());
        if (keeps) {
          REQUIRE(r.run(r.on.keep("/settings of it.txt", "20")).ok());
          REQUIRE(r.run(r.on.keep("/settings of it.txt", "21")).ok());
        }
        r.at_the_pc([](desk& pc) {
          REQUIRE(pc.run(pc.on.repair()).ok()); // the mark of a drive that was open
          REQUIRE(pc.run(pc.on.append(log_path, note)).ok());
          pc.add_photos();
        });
        const auto first = r.run(r.on.append(log_path, "two\n"));
        // A wire that says nothing: the call finds out in the middle.
        CHECK_EQ(first.ok(), wire != slot_kind::tied);
        CHECK_EQ(first.was_away, !first.ok());
        CHECK_EQ(r.on.is_open(), first.ok());
        if (!first.ok())
          CHECK(r.run(r.on.append(log_path, "two\n")).ok());
        contents after = r.bytes();
        desk pc{after};
        CHECK_EQ(pc.text(log_path), "one\n" + std::string(note) + "two\n");
        CHECK(pc.has_photos());
        CHECK_EQ(pc.text("/settings of it.txt"), keeps ? "21" : "(none)");
      }
}

TEST_CASE("no call answers from what it read before the card was away") {
  for (const slot_kind wire : {slot_kind::no_wire, slot_kind::wire})
    for (int call = 0; call < 5; ++call) {
      rig r(fresh(false), wire);
      REQUIRE(r.run(r.on.open()).ok());
      REQUIRE(r.run(r.on.append(log_path, "one\n")).ok());
      CHECK_EQ(r.text(log_path), "one\n");
      r.at_the_pc([](desk& pc) {
        REQUIRE(pc.run(pc.on.repair()).ok());
        REQUIRE(pc.run(pc.on.keep(log_path, "other\n")).ok());
      });
      if (call == 0)
        CHECK(r.run(r.on.list("/")).ok());
      else if (call == 1)
        CHECK(r.run(r.on.holds(log_path)).value == true);
      else if (call == 2)
        CHECK(r.run(r.on.close()).ok()); // nothing was lost
      else if (call == 3)
        CHECK(r.run(r.on.open()).ok());
      else
        CHECK(r.run(r.on.repair()).ok());
      CHECK_EQ(r.on.is_open(), call != 2);
      CHECK_EQ(r.text(log_path), "other\n");
    }
}

// What a wire that is tied to ground costs: the first call that needs the card throws, and until
// then answers can be the old card's. What it does not: nothing of it gets to the next card.
TEST_CASE("over a tied wire the first call that needs the next card throws and writes nothing") {
  static constexpr std::string_view other = "/other.txt";
  struct {
    const char* name;
    task<void> (*work)(any_drive<decltype(rig::card)>&);
    bool from_memory = false, is_change = false;
  } const calls[] = {
      {"open", [](auto& on) { return on.open(); }, true},
      {"holds", [](auto& on) -> task<void> { (void)co_await on.holds(other); }, true},
      {"list", [](auto& on) -> task<void> { (void)co_await on.list("/"); }, true},
      {"close", [](auto& on) { return on.close(); }},
      {"repair", [](auto& on) { return on.repair(); }},
      {"free_bytes", [](auto& on) -> task<void> { (void)co_await on.free_bytes(); }},
      {"append", [](auto& on) { return on.append(log_path, "two\n"); }, false, true},
      {"keep", [](auto& on) { return on.keep(other, "mine"); }, false, true},
      {"make_directory", [](auto& on) { return on.make_directory("/logs"); }, false, true},
      {"remove", [](auto& on) -> task<void> { (void)co_await on.remove(other); }, false, true},
  };
  for (const bool exfat : {false, true})
    for (const auto& call : calls) {
      rig r(fresh(exfat), slot_kind::tied);
      REQUIRE(r.run(r.on.open()).ok());
      REQUIRE(r.run(r.on.append(log_path, "one\n")).ok());
      REQUIRE(r.run(r.on.append(other, "ours")).ok());
      contents theirs = fresh(false);
      {
        desk pc{theirs};
        REQUIRE(pc.run(pc.on.append(other, "THEIRS")).ok());
      }
      r.at_the_pc([&](desk& pc) { *pc.media = theirs; });
      const auto first = r.run(call.work(r.on));
      CHECK_EQ(std::string(call.name) + (first.ok() ? " answers" : " throws"),
               std::string(call.name) + (call.from_memory ? " answers" : " throws"));
      CHECK_EQ(first.is_io_failure, !call.from_memory);
      CHECK_EQ(first.was_away, call.is_change);
      CHECK_EQ(r.on.is_open(), call.from_memory);
      CHECK(r.bytes() == theirs);
      if (call.from_memory) {
        // For as long as no call needs the card: the file is on the one that has gone.
        for (int i = 0; i < 3; ++i)
          CHECK(r.run(r.on.holds(log_path)).value == true);
        CHECK(r.run(r.on.append(log_path, "two\n")).was_away);
        CHECK(r.bytes() == theirs);
      }
      CHECK(r.run(r.on.holds(log_path)).value == false);
      CHECK(r.run(r.on.append(log_path, "three\n")).ok());
      CHECK_EQ(r.text(log_path), "three\n");
      CHECK_EQ(r.text(other), "THEIRS");
    }
}

TEST_CASE("over a tied wire a partition is not erased that was shown of another card") {
  contents ours(blocks * 512);
  const std::array<partition::mbr_entry, 1> entry{{{.type = 0x83, .first = 2048, .count = 4096}}};
  REQUIRE(partition::build_mbr(std::span(ours).first(512), entry, 7));
  ours[2048 * 512 + 1080] = std::byte{0x53};
  for (const slot_kind wire : all_slots) {
    rig r(ours, wire);
    const auto shown = r.run(r.on.partition_to_erase());
    REQUIRE(shown.ok());
    // The table is the same to the byte, as on a card that was copied.
    r.at_the_pc([](desk& pc) { (*pc.media)[2048 * 512 + 2000] = std::byte{1}; });
    const contents theirs = r.bytes();
    CHECK(!r.run(r.on.erase_partition(*shown.value)).ok());
    CHECK(r.bytes() == theirs);
    const auto again = r.run(r.on.partition_to_erase());
    REQUIRE(again.ok());
    CHECK(r.run(r.on.erase_partition(*again.value)).ok());
    CHECK_EQ(r.text(log_path), "");
  }
}

TEST_CASE("a file that is read in parts is not put together from two cards") {
  for (const slot_kind wire : {slot_kind::no_wire, slot_kind::wire}) {
    rig r(fresh(false), wire);
    REQUIRE(r.run(r.on.keep("/PHOTO1.JPG", photo)).ok());
    REQUIRE(r.run(r.on.open()).ok());
    std::array<char, 3000> part;
    REQUIRE(r.run(r.on.read("/PHOTO1.JPG", 0, std::span<char>(part))).ok());
    r.at_the_pc([](desk& pc) {
      REQUIRE(pc.run(pc.on.repair()).ok());
      REQUIRE(pc.run(pc.on.keep("/PHOTO1.JPG", std::string(5000, 'q'))).ok());
    });
    CHECK(r.run(r.on.read("/PHOTO1.JPG", 3000, std::span<char>(part))).was_away);
    CHECK(!r.on.is_open());
    const auto again = r.run(r.on.read("/PHOTO1.JPG", 0, std::span<char>(part)));
    REQUIRE(again.ok());
    CHECK_EQ((**again.value)[0], 'q');
  }
}

TEST_CASE("remove() and keep() take no file of a card that was put in for the open one") {
  constexpr std::string_view picture = "/IMG_0001.JPG";
  for (const slot_kind wire : {slot_kind::no_wire, slot_kind::wire})
    for (const bool exfat : {false, true})
      for (int call = 0; call < 4; ++call) {
        rig r(fresh(false), wire);
        REQUIRE(r.run(r.on.open()).ok());
        REQUIRE(r.run(r.on.append(picture, "ours")).ok());
        contents theirs = fresh(exfat);
        {
          desk pc{theirs};
          REQUIRE(pc.run(pc.on.append(picture, "THEIRS")).ok());
        }
        r.at_the_pc([&](desk& pc) { *pc.media = theirs; });
        const auto made = call == 0   ? r.run(r.on.keep(picture, "new"))
                          : call == 1 ? r.run(r.on.append("/log.txt", "one\n"))
                          : call == 2 ? r.run(r.on.make_directory("/logs"))
                                      : outcome<void>{};
        const bool gone_on = call == 1 || call == 2;
        if (call == 3) {
          const auto removed = r.run(r.on.remove(picture));
          CHECK(removed.was_away);
        } else {
          CHECK_EQ(made.ok(), gone_on);
          CHECK_EQ(made.was_away, !gone_on);
        }
        CHECK_EQ(r.on.is_open(), gone_on);
        CHECK_EQ(r.text(picture), "THEIRS");
        if (!gone_on) {
          CHECK(r.bytes() == theirs);
          // The drive is closed now, and says nothing of the card that it finds.
          CHECK(r.run(r.on.remove(picture)).value == true);
          CHECK_EQ(r.text(picture), "(none)");
        }
      }
}

TEST_CASE("an open drive goes on with a card of the other kind that takes the place of its own") {
  for (const slot_kind wire : {slot_kind::no_wire, slot_kind::wire})
    for (const bool exfat : {false, true}) {
      rig r(fresh(exfat), wire);
      REQUIRE(r.run(r.on.open()).ok());
      REQUIRE(r.run(r.on.append(log_path, "one\n")).ok());
      const contents other = fresh(!exfat);
      r.at_the_pc([&](desk& pc) { *pc.media = other; });
      CHECK(r.run(r.on.append(log_path, "two\n")).ok());
      CHECK(r.on.is_open());
      CHECK_EQ(r.text(log_path), "two\n");
    }
}

TEST_CASE("a card that goes to a PC in the middle of a call loses nothing of the PC's") {
  unsigned interrupted = 0;
  for (unsigned way = 0; way < 24; ++way) {
    const bool exfat = way & 1, keeps = way & 2, holds_open = way & 4;
    const slot_kind wire = all_slots[way / 8];
    contents start = fresh(exfat);
    {
      desk shop{start};
      REQUIRE(shop.run(shop.on.append(log_path, "one\n")).ok());
      REQUIRE(shop.run(shop.on.keep("/settings of it.txt", "20")).ok());
    }
    for (std::size_t after = 1;; ++after) {
      rig r(start, wire);
      r.inside.log.clear();
      if (holds_open)
        REQUIRE(r.run(r.on.open()).ok());
      const std::size_t before = r.inside.log.size();
      bool went = false;
      std::string seen; // the log, as the PC leaves it
      r.each_pass = [&] {
        if (went || r.inside.log.size() < before + after)
          return;
        went = true;
        r.at_the_pc([&](desk& pc) {
          REQUIRE(pc.run(pc.on.repair()).ok());
          REQUIRE(pc.run(pc.on.append(log_path, note)).ok());
          pc.add_photos();
          seen = pc.text(log_path);
        });
      };
      const auto change = [&] {
        return keeps ? r.on.keep("/settings of it.txt", "21") : r.on.append(log_path, "two\n");
      };
      const bool first = r.run(change()).ok();
      r.each_pass = nullptr;
      if (!went)
        break; // the call has fewer commands than that
      ++interrupted;
      if (!first) {
        CHECK(!r.on.is_open());
        CHECK(r.run(change()).ok());
      }
      (void)r.run(r.on.close());
      contents end = r.bytes();
      desk pc{end};
      CHECK(pc.has_photos());
      const std::string log = pc.text(log_path);
      CHECK(log.starts_with(seen));
      if (!keeps)
        CHECK_EQ(log, first && seen.contains("two") ? seen : seen + "two\n");
      else
        CHECK_EQ(pc.text("/settings of it.txt"), "21");
    }
  }
  CHECK(interrupted > 200);
}

TEST_CASE("what a program had not saved does not get to a card that was away") {
  for (const slot_kind wire : all_slots)
    for (std::size_t after = 1;; ++after) {
      rig r(fresh(false), wire);
      fat::drive on(r.card, {.ours = log_path});
      REQUIRE(r.run(on.append(log_path, "one\n")).ok());
      REQUIRE(r.run(on.open()).ok());
      std::vector<std::byte> mine(60'000, std::byte{'m'});
      const auto file = r.run(on.volume().open("/mine.txt", {.create = true}));
      REQUIRE(file.ok());
      auto opened = **file.value;
      auto data = lease::borrow(mine);
      data.commit(static_cast<std::uint32_t>(mine.size()));
      REQUIRE(r.run(on.volume().write(opened, 0, std::move(data))).ok());
      const std::size_t before = r.inside.log.size();
      bool went = false;
      r.each_pass = [&] {
        if (went || r.inside.log.size() < before + after)
          return;
        went = true;
        r.at_the_pc([](desk& pc) {
          REQUIRE(pc.run(pc.on.repair()).ok());
          pc.add_photos();
        });
      };
      (void)r.run(on.append(log_path, "two\n"));
      r.each_pass = nullptr;
      if (!went)
        break;
      (void)r.run(on.close());
      contents end = r.bytes();
      desk pc{end};
      CHECK(pc.has_photos());
    }
}

TEST_CASE("the user of volume() writes nothing to a card that was away, until a call has looked") {
  for (const slot_kind wire : all_slots)
    for (const bool looks : {false, true}) {
      rig r(fresh(false), wire);
      fat::drive on(r.card, {.ours = log_path});
      REQUIRE(r.run(on.append(log_path, "one\n")).ok());
      REQUIRE(r.run(on.open()).ok());
      std::vector<std::byte> mine(700, std::byte{'m'});
      fat::file opened;
      const auto open_it = [&] {
        const auto got = r.run(on.volume().open("/mine.txt", {.create = true}));
        REQUIRE(got.ok());
        REQUIRE(got.value->has_value());
        opened = **got.value;
      };
      const auto write = [&](std::uint64_t at) {
        auto data = lease::borrow(mine);
        data.commit(700);
        const auto got = r.run(on.volume().write(opened, at, std::move(data)));
        return got.ok() && got.value->first.has_value();
      };
      const auto sync = [&] { return r.run(on.volume().sync()).value->has_value(); };
      open_it();
      REQUIRE(write(0));
      REQUIRE(sync());
      REQUIRE(write(700)); // and not synced
      r.at_the_pc([](desk& pc) {
        REQUIRE(pc.run(pc.on.repair()).ok());
        pc.add_photos();
      });
      const contents left = r.bytes();
      if (!looks) {
        for (int i = 0; i < 5; ++i) {
          (void)write(1400 + 700 * std::uint64_t(i));
          CHECK(!sync());
        }
        CHECK(r.bytes() == left);
      }
      // What was not synced is lost, and the call says so, once.
      CHECK(r.run(on.append(log_path, "two\n")).was_away);
      CHECK(!on.is_open());
      REQUIRE(r.run(on.open()).ok());
      open_it();
      CHECK(write(0));
      CHECK(sync());
      REQUIRE(r.run(on.close()).ok());
      contents end = r.bytes();
      desk pc{end};
      CHECK(pc.has_photos());
      CHECK_EQ(pc.text(log_path), "one\n");
    }
}

TEST_CASE("a stranger's marked card that takes the place of ours is not repaired") {
  for (const slot_kind wire : {slot_kind::no_wire, slot_kind::wire}) {
    rig r(fresh(false), wire);
    REQUIRE(r.run(r.on.open()).ok());
    REQUIRE(r.run(r.on.append(log_path, "one\n")).ok());
    // A drive that is open leaves its mark, and this card has no file of ours.
    contents theirs = fresh(false);
    {
      desk pc{theirs};
      REQUIRE(pc.run(pc.on.open()).ok());
      REQUIRE(pc.run(pc.on.append("/film.mp4", "their film")).ok());
      pc.on.forget();
    }
    r.at_the_pc([&](desk& pc) { *pc.media = theirs; });
    for (int i = 0; i < 2; ++i) {
      CHECK(r.run(r.on.append(log_path, "two\n")).text.contains("repair() it"));
      CHECK(!r.on.is_open());
    }
    CHECK(r.bytes() == theirs);
  }
}
