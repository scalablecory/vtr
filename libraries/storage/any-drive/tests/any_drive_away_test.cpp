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
  bool done = false, was_away = false;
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

// The slot with a card in it, and a drive for the card.
struct rig {
  rig(const contents& start, bool wire) {
    put(start);
    if (!wire)
      host.inserted.reset();
  }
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
    if (host.inserted)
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

TEST_CASE("a card that was at a PC keeps what the PC wrote, and the next call says it was away") {
  for (const bool exfat : {false, true})
    for (const bool wire : {false, true})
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
        CHECK(first.was_away);
        CHECK(!r.on.is_open());
        CHECK(r.run(r.on.append(log_path, "two\n")).ok());
        contents after = r.bytes();
        desk pc{after};
        CHECK_EQ(pc.text(log_path), "one\n" + std::string(note) + "two\n");
        CHECK(pc.has_photos());
        CHECK_EQ(pc.text("/settings of it.txt"), keeps ? "21" : "(none)");
      }
}

TEST_CASE("no call answers from what it read before the card was away") {
  for (const bool wire : {false, true})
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
        CHECK(r.run(r.on.list("/")).was_away);
      else if (call == 1)
        CHECK(r.run(r.on.holds(log_path)).was_away);
      else if (call == 2)
        CHECK(r.run(r.on.close()).was_away);
      else if (call == 3) // these two are asked for the card that is there
        CHECK(r.run(r.on.open()).ok());
      else
        CHECK(r.run(r.on.repair()).ok());
      CHECK_EQ(r.on.is_open(), call > 2);
      CHECK_EQ(r.text(log_path), "other\n");
    }
}

TEST_CASE("a card that goes to a PC in the middle of a call loses nothing of the PC's") {
  unsigned interrupted = 0;
  for (unsigned way = 0; way < 16; ++way) {
    const bool exfat = way & 1, wire = way & 2, keeps = way & 4, holds_open = way & 8;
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
  for (const bool wire : {false, true})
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

TEST_CASE("a stranger's marked card that takes the place of ours is not repaired") {
  for (const bool wire : {false, true}) {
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
    CHECK(r.run(r.on.append(log_path, "two\n")).was_away);
    const auto second = r.run(r.on.append(log_path, "two\n"));
    CHECK(second.text.contains("repair() it"));
    CHECK(r.bytes() == theirs);
  }
}
