// drive: append(), keep() and load(): what they leave on the card, through failed flushes, power
// cuts at each write and full cards, and how many flushes they take. What they do without
// memory is in drive_refused_test and drive_step_test.
#include "kit.hpp"

#include <array>
#include <cstdio>

using namespace drive_tests;
using drive_error = vtr::drive::error;

namespace {

constexpr std::string_view ours = "/station-7.csv", settings = "/station-7.txt";

// A sound card with /other.txt, the settings "20 degrees\n", and the log "one\n".
const std::vector<std::byte>& prepared() {
  static const std::vector<std::byte> bytes = [] {
    card one(4096);
    slot in;
    in.put(one);
    test_drive on(in, {.ours = ours});
    REQUIRE(run(in, on.erase_and_format()).ok());
    REQUIRE(run(in, on.append("/other.txt", "other")).ok());
    REQUIRE(run(in, on.append(ours, "one\n")).ok());
    REQUIRE(run(in, on.keep(settings, "20 degrees\n")).ok());
    return one.bytes();
  }();
  return bytes;
}

struct rig {
  explicit rig(card& one, drive::options how = {.ours = ours}) : on(in, how) { in.put(one); }
  slot in;
  test_drive on;
};
// The same with a clock.
struct dated_rig {
  explicit dated_rig(card& one) : on(in, clock, {.ours = ours}) { in.put(one); }
  slot in;
  set_clock clock;
  dated_drive on;
};

std::vector<std::string> names_on(card& one) {
  bare_volume v(one);
  REQUIRE(v.mount(true));
  return v.names();
}

// A volume with these files, not unmounted when `cut`.
struct made_file {
  std::string_view path, text;
};
card with_files(std::initializer_list<made_file> files, bool cut = false) {
  card one(prepared());
  bare_volume v(one);
  REQUIRE(v.mount());
  REQUIRE(run(v.dev, v.vol.remove(settings)).value->has_value());
  for (const made_file& f : files)
    v.put(f.path, f.text);
  if (!cut)
    REQUIRE(v.unmount());
  return card(v.bytes);
}

std::string beside(std::string_view path, std::string_view text) {
  std::array<char, 9> digits{};
  std::snprintf(digits.data(), digits.size(), "%08X",
                static_cast<unsigned>(crc32(std::as_bytes(std::span(text)))));
  return std::string(path) + "." + digits.data() + ".new";
}

} // namespace

TEST_CASE("append() makes a file, and adds to it") {
  card one(prepared());
  rig r(one);
  REQUIRE(run(r.in, r.on.append("/new.txt", "a")).ok());
  REQUIRE(run(r.in, r.on.append("/new.txt", std::string(3000, 'b'))).ok());
  REQUIRE(run(r.in, r.on.append("/new.txt", "")).ok());
  CHECK(loaded(one, "/new.txt") == "a" + std::string(3000, 'b'));
  CHECK(loaded(one, ours) == "one\n");
}

TEST_CASE("load() gives a file, nothing for none, and refuses one that is too long") {
  card one(prepared());
  rig r(one);
  std::array<char, 4> four;
  CHECK(text_of(*run(r.in, r.on.load(ours, four)).value) == "one\n");
  std::array<char, 3> three;
  const auto lost = run(r.in, r.on.load(ours, three));
  CHECK(lost.is(drive_error::too_long));
  CHECK(lost.kind == thrown::invalid_argument);
  CHECK(!*run(r.in, r.on.load("/none.txt", four)).value);
  CHECK(!*run(r.in, r.on.load("/none/none.txt", four)).value);
  REQUIRE(run(r.in, r.on.append("/empty.txt", "")).ok());
  CHECK(text_of(*run(r.in, r.on.load("/empty.txt", four)).value).empty());
  std::array<std::byte, 9> bytes;
  const auto raw = run(r.in, r.on.load(ours, bytes));
  CHECK_EQ((*raw.value)->size(), 4u);
  CHECK((*raw.value)->data() == bytes.data());
}

TEST_CASE("a directory's path is the volume's is_dir, and holds() says no") {
  card one(prepared());
  rig r(one);
  REQUIRE(run(r.in, r.on.open()).ok());
  REQUIRE(run(r.in, r.on.volume().mkdir("/logs")).value->has_value());
  std::array<char, 4> four;
  CHECK(run(r.in, r.on.append("/logs", "x")).is(kit::error::is_dir));
  CHECK(run(r.in, r.on.keep("/logs", "x")).is(kit::error::is_dir));
  CHECK(run(r.in, r.on.load("/logs", four)).is(kit::error::is_dir));
  CHECK(run(r.in, r.on.holds("/logs")).value == false);
  // And files in it are as those in the first directory.
  REQUIRE(run(r.in, r.on.append("/logs/a.txt", "a")).ok());
  REQUIRE(run(r.in, r.on.keep("/logs/b.txt", "b")).ok());
  REQUIRE(run(r.in, r.on.close()).ok());
  CHECK(loaded(one, "/logs/a.txt") == "a");
  CHECK(loaded(one, "/logs/b.txt") == "b");
}

TEST_CASE("holds() finds the file, also the one that a cut left beside its name") {
  card one = with_files({{beside(settings, "21"), "21"}});
  rig r(one);
  CHECK(run(r.in, r.on.holds(ours)).value == true);
  CHECK(run(r.in, r.on.holds(settings)).value == true);
  CHECK(run(r.in, r.on.holds("/none.txt")).value == false);
  CHECK_EQ(r.in.changes(), 0u);
  r.in.put(nullptr);
  CHECK(run(r.in, r.on.holds(ours)).is(drive_error::no_medium));
}

TEST_CASE("keep() replaces a file whole and leaves nothing beside it") {
  card one(prepared());
  rig r(one);
  const std::string longer(5000, 'x');
  for (const std::string_view text : {std::string_view("21"), std::string_view(longer),
                                      std::string_view(""), std::string_view("22")}) {
    REQUIRE(run(r.in, r.on.keep(settings, text)).ok());
    CHECK(loaded(one, settings) == text);
    CHECK_EQ(names_on(one).size(), 3u);
  }
  CHECK(loaded(one, "/other.txt") == "other");
}

TEST_CASE("a keep() takes 15 flushes with FAT and 7 with exFAT, and a few to open and close") {
  card one(prepared());
  rig r(one);
  REQUIRE(run(r.in, r.on.keep(settings, "21")).ok());
  const unsigned with_open = r.in.flushes;
  REQUIRE(run(r.in, r.on.open()).ok());
  REQUIRE(run(r.in, r.on.append(ours, "two\n")).ok());
  const unsigned before = r.in.flushes;
  REQUIRE(run(r.in, r.on.keep(settings, "22")).ok());
  const unsigned open = r.in.flushes - before;
  CHECK_EQ(open, kit::is_exfat ? 7u : 15u);
  CHECK_EQ(with_open, kit::is_exfat ? 9u : 17u);
}

TEST_CASE("an append() on an open drive takes two writes, each with a flush") {
  card one(prepared());
  rig r(one);
  REQUIRE(run(r.in, r.on.append(ours, "two\n")).ok());
  const unsigned with_open = r.in.flushes;
  REQUIRE(run(r.in, r.on.open()).ok());
  REQUIRE(run(r.in, r.on.append(ours, "three\n")).ok());
  const unsigned before = r.in.flushes, writes = r.in.writes;
  REQUIRE(run(r.in, r.on.append(ours, "four\n")).ok());
  CHECK_EQ(r.in.flushes - before, 2u); // the bytes, then their number
  CHECK_EQ(r.in.writes - writes, 2u);
  CHECK_EQ(with_open, 4u); // and the volume's mark, set and cleared
}

TEST_CASE("load() reads by one rule: the file with bytes, else a whole one beside it") {
  const std::string whole = beside(settings, "new"), other = beside(settings, "xyz");
  const struct {
    std::initializer_list<made_file> files;
    std::string want;
  } cases[] = {
      {{{settings, "old"}, {whole, "new"}}, "old"},
      {{{whole, "new"}}, "new"},
      {{{settings, ""}, {whole, "new"}}, "new"}, // a rename that was broken off
      {{{settings, "new"}, {whole, ""}}, "new"}, // and the same the other way
      {{{whole, "ne"}}, "(none)"},               // a part
      {{{settings, ""}, {whole, "ne"}}, ""},
      {{{other, "xy"}, {whole, "new"}}, "new"}, // the second beside it
      {{{"/station-7.txt.new", "new"}}, "(none)"},
  };
  for (const auto& c : cases) {
    card one = with_files(c.files);
    CHECK(loaded(one, settings) == c.want);
    // The next keep() tidies up, whatever it finds.
    rig r(one);
    REQUIRE(run(r.in, r.on.keep(settings, "22")).ok());
    CHECK(loaded(one, settings) == "22");
    unsigned besides = 0;
    for (const std::string& name : names_on(one))
      besides +=
          drive::detail::checksum_beside(name, settings.substr(1), std::identity{}).has_value();
    CHECK_EQ(besides, 0u);
  }
}

TEST_CASE("a file beside a name that has no room in the memory is not read for its checksum") {
  const std::string long_text(200'000, 'l');
  card one = with_files({{beside(settings, long_text), long_text}});
  rig r(one);
  std::array<char, 3> three;
  CHECK(run(r.in, r.on.load(settings, three)).is(drive_error::too_long));
  CHECK(r.in.reads < 50); // the file has 391 blocks

  card two =
      with_files({{beside(settings, long_text), long_text}, {beside(settings, "new"), "new"}});
  rig s(two);
  CHECK(text_of(*run(s.in, s.on.load(settings, three)).value) == "new");
}

TEST_CASE("more files beside a name than keep() can leave are corrupt, and a keep() removes some") {
  std::vector<std::string> names;
  for (int i = 0; i < 9; ++i)
    names.push_back(beside(settings, std::to_string(i)));
  const auto with = [&](std::size_t count) {
    card one = with_files({});
    bare_volume v(one);
    REQUIRE(v.mount());
    for (std::size_t i = 0; i < count; ++i)
      v.put(names[i], "");
    REQUIRE(v.unmount());
    return card(v.bytes);
  };
  card eight = with(8), nine = with(9);
  CHECK(loaded(eight, settings) == "(none)");
  rig r(nine);
  std::array<char, 3> three;
  CHECK(run(r.in, r.on.load(settings, three)).is(kit::error::corrupt));
  CHECK(run(r.in, r.on.keep(settings, "22")).is(kit::error::corrupt));
  REQUIRE(run(r.in, r.on.keep(settings, "22")).ok());
  CHECK(loaded(nine, settings) == "22");
  CHECK_EQ(names_on(nine).size(), names_on(eight).size() - 8 + 1);
}

TEST_CASE("a directory with the name of the file beside is said, and it and the old file stay") {
  for (const std::string_view text : {"", "22"}) {
    card one(prepared());
    rig r(one);
    const std::string in_the_way = beside(settings, text);
    REQUIRE(run(r.in, r.on.open()).ok());
    REQUIRE(run(r.in, r.on.volume().mkdir(in_the_way)).value->has_value());
    CHECK(run(r.in, r.on.keep(settings, text)).is(kit::error::is_dir));
    CHECK(run(r.in, r.on.volume().stat(in_the_way)).value->has_value());
    REQUIRE(run(r.in, r.on.close()).ok());
    CHECK(loaded(one, settings) == "20 degrees\n");
  }
}

TEST_CASE("append() goes on with the bytes that a cut keep() left beside the file's name") {
  const std::string whole = beside(settings, "new");
  const struct {
    std::initializer_list<made_file> files;
    std::string want;
  } cases[] = {{{{whole, "new"}}, "new+"},
               {{{settings, ""}, {whole, "new"}}, "new+"},
               {{{settings, "old"}, {whole, "new"}}, "old+"},
               {{{whole, "ne"}}, "+"}};
  for (const auto& c : cases) {
    card one = with_files(c.files);
    rig r(one);
    REQUIRE(run(r.in, r.on.append(settings, "+")).ok());
    CHECK_EQ(loaded(one, settings), c.want);
  }
}

// A log grows from 255 to 256 bytes. Torn between the bytes of FAT's size, that reads 0, and then
// a file beside the log would pass for it.
TEST_CASE("what a cut keep() left beside a file goes before append() writes to that file") {
  const std::string log(255, 'x');
  card start = with_files({{settings, log}, {beside(settings, "never kept"), "never kept"}});
  for (unsigned at = 1;; ++at) {
    card one(start.bytes());
    rig r(one);
    one.dev.cut_power_after_writes(at, {.seed = at});
    const bool done = run(r.in, r.on.append(settings, "+")).ok();
    one.dev.power_on();
    const std::string found = loaded(one, settings);
    CHECK(done ? found == log + "+" : !found.starts_with("never"));
    bare_volume v(one);
    REQUIRE(v.mount(true));
    const auto names = v.names();
    const bool stale =
        std::ranges::any_of(names, [](const auto& n) { return n.ends_with(".new"); });
    CHECK(!stale || found == log); // it is there only while the log is as it was
    if (done) {
      CHECK(!stale);
      return;
    }
  }
}

TEST_CASE("a path so long that no file fits beside it is refused, and the old file stays") {
  card one(prepared());
  rig r(one);
  const std::string name = "/" + std::string(250, 'n');
  REQUIRE(run(r.in, r.on.append(name, "old")).ok());
  CHECK(run(r.in, r.on.keep(name, "new")).is(kit::error::invalid_name));
  CHECK(loaded(one, name) == "old");
  CHECK(!run(r.in, r.on.keep(std::string(1500, 'n'), "new")).ok());
}

TEST_CASE("on a full card append() and keep() say no_space, and the old bytes stay") {
  card one(prepared());
  rig r(one);
  const std::string most(1'900'000, 'm');
  REQUIRE(run(r.in, r.on.append("/film", most)).ok());
  const std::string large(200'000, 'l');
  for (const bool open : {false, true}) {
    if (open)
      REQUIRE(run(r.in, r.on.open()).ok());
    const auto appended = run(r.in, r.on.append(ours, large));
    CHECK(appended.is(kit::error::no_space));
    CHECK(appended.kind == thrown::out_of_space);
    CHECK(run(r.in, r.on.keep(settings, large)).is(kit::error::no_space));
    CHECK_EQ(r.on.is_open(), open);
    CHECK(loaded(one, ours) == "one\n");
    CHECK(loaded(one, settings) == "20 degrees\n");
    CHECK_EQ(names_on(one).size(), 4u); // nothing beside it
  }
  REQUIRE(run(r.in, r.on.keep(settings, "21")).ok());
}

// Each write and flush of a change fails once. The disk loses writes in a failed flush and goes
// on showing them (decision 0241); then the power goes, with all that was not flushed.
TEST_CASE("a write or a flush that fails once costs nothing, as the power cut after it shows") {
  for (const bool keeps : {false, true}) {
    // The writes and the flushes alone, so that each has its turn.
    const unsigned changes = !keeps ? 4 : kit::is_exfat ? 14 : 24;
    unsigned failures = 0;
    for (const std::uint64_t seed : {1, 2, 3, 4})
      for (unsigned at = 1;; ++at) {
        card one(prepared(), {.seed = seed});
        rig r(one);
        REQUIRE(run(r.in, r.on.open()).ok());
        const auto change = [&] {
          return keeps ? run(r.in, r.on.keep(settings, "21 degrees\n"))
                       : run(r.in, r.on.append(ours, "two\n"));
        };
        r.in.fail_at = at;
        const auto made = change();
        if (!r.in.failed) {
          CHECK(at > changes);
          break;
        }
        ++failures;
        CHECK(made.ok());
        CHECK(r.on.is_open());
        one.dev.power_cut(block::lose_every_unflushed_write);
        one.dev.power_on();
        CHECK(loaded(one, keeps ? settings : ours) == (keeps ? "21 degrees\n" : "one\ntwo\n"));
        CHECK(loaded(one, "/other.txt") == "other");
        rig after(one);
        REQUIRE(run(after.in, after.on.open()).ok()); // it knows its card, and repairs it
        REQUIRE(run(after.in, after.on.close()).ok());
        bare_volume v(one);
        REQUIRE(v.mount(true));
        CHECK_EQ(v.faults(), 0u);
        CHECK_EQ(v.names().size(), 3u);
      }
    CHECK(failures >= 4 * changes);
  }
}

namespace {

// The changes of a card whose directory takes several sectors, so that a file's old name, its new
// one and the one beside it are not written together.
enum class changing : unsigned { append, keep, remove, count };
const std::vector<std::byte>& with_many_names() {
  static const std::vector<std::byte> bytes = [] {
    card one(prepared());
    slot in;
    in.put(one);
    test_drive on(in, {.ours = ours});
    for (unsigned number = 0; number < 12; ++number)
      REQUIRE(
          run(in, on.append("/a file with a name of its own " + std::to_string(number), "x")).ok());
    return one.bytes();
  }();
  return bytes;
}
std::string made(rig& r, changing what) {
  switch (what) {
  case changing::append: // into clusters that the file does not have yet
    return run(r.in, r.on.append(settings, std::string(9000, 'y'))).text;
  case changing::keep:
    return run(r.in, r.on.keep(settings, "21 degrees\n")).text;
  default:
    return run(r.in, r.on.remove(settings)).text;
  }
}
// The card after a power cut, when the change was made and the drive closed.
void check_is_safe(card& one, changing what) {
  one.dev.power_cut(block::lose_every_unflushed_write);
  one.dev.power_on();
  const std::string now = loaded(one, settings);
  CHECK(now == (what == changing::append ? "20 degrees\n" + std::string(9000, 'y')
                : what == changing::keep ? "21 degrees\n"
                                         : "(none)"));
  CHECK(loaded(one, "/other.txt") == "other");
  bare_volume v(one);
  REQUIRE(v.mount(true));
  CHECK_EQ(v.faults(), 0u);
  CHECK_EQ(v.names().size(), what == changing::remove ? 14u : 15u);
}

} // namespace

TEST_CASE("what a failed flush lost of a name or a table is written again") {
  for (unsigned what = 0; what < static_cast<unsigned>(changing::count); ++what)
    for (const std::uint64_t seed : {1, 2, 3, 4, 5, 6})
      for (unsigned at = 1;; ++at) {
        card one(with_many_names(), {.seed = seed});
        rig r(one);
        REQUIRE(run(r.in, r.on.open()).ok());
        r.in.fail_at = at;
        CHECK(made(r, static_cast<changing>(what)).empty());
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
    for (const bool looks : {false, true})
      for (const std::uint64_t seed : {1, 2, 3, 4, 5, 6})
        for (unsigned at = 1;; ++at) {
          card one(with_many_names(), {.seed = seed});
          rig r(one);
          REQUIRE(run(r.in, r.on.open()).ok());
          r.in.fail_at = at;
          r.in.fail_count = 1000;
          const bool is_made = made(r, change).empty();
          if (!r.in.failed) {
            CHECK(at > 4);
            break;
          }
          CHECK(!is_made);
          r.in.fail_at = 0;
          std::vector<char> memory(20'000);
          if (looks)
            REQUIRE(run(r.in, r.on.load(settings, std::span(memory))).ok());
          REQUIRE(made(r, change).empty());
          REQUIRE(run(r.in, r.on.close()).ok());
          check_is_safe(one, change);
        }
}

TEST_CASE("a change that the device never saves is tried five times, and nothing old is lost") {
  for (const bool keeps : {false, true}) {
    card one(prepared());
    rig r(one);
    REQUIRE(run(r.in, r.on.open()).ok());
    r.in.never_saved = "two\n";
    const auto lost =
        keeps ? run(r.in, r.on.keep(settings, "two\n")) : run(r.in, r.on.append(ours, "two\n"));
    CHECK(lost.kind == thrown::io_failure);
    CHECK_EQ(r.in.not_saved, 5u);
    CHECK(!r.on.is_open());
    r.in.never_saved = {};
    REQUIRE(run(r.in, r.on.append(ours, "three\n")).ok());
    const std::string all = loaded(one, ours);
    CHECK(all == "one\nthree\n" || all == "one\ntwo\nthree\n");
    CHECK(loaded(one, settings) == "20 degrees\n");
  }
}

TEST_CASE("a device whose flushes all fail ends the call, and the drive is closed") {
  for (const bool keeps : {false, true}) {
    card one(prepared());
    rig r(one);
    REQUIRE(run(r.in, r.on.open()).ok());
    r.in.flushes_fail = true;
    const auto lost =
        keeps ? run(r.in, r.on.keep(settings, "21")) : run(r.in, r.on.append(ours, "two\n"));
    CHECK(lost.kind == thrown::io_failure);
    CHECK(lost.is(kit::error::io) || lost.is(kit::error::writes_lost));
    CHECK(!r.on.is_open());
    CHECK(r.in.flushes < 10); // the next mount fails, too
    r.in.flushes_fail = false;
    REQUIRE(run(r.in, r.on.append(ours, "three\n")).ok()); // the next call begins anew
    const std::string all = loaded(one, ours);
    CHECK(all == "one\nthree\n" || all == "one\ntwo\nthree\n");
  }
}

TEST_CASE("what a program wrote itself and the disk lost is not this call's: it throws") {
  card one(prepared());
  rig r(one);
  REQUIRE(run(r.in, r.on.open()).ok());
  auto file = run(r.in, r.on.volume().open("/mine", {.create = true}));
  std::vector<std::byte> mine(5000);
  lease data = lease::borrow(mine);
  data.commit(5000);
  REQUIRE(
      run(r.in, r.on.volume().write(**file.value, 0, std::move(data))).value->first.has_value());
  r.in.flushes_fail = true;
  (void)run(r.in, r.on.volume().sync());
  r.in.flushes_fail = false;
  CHECK(run(r.in, r.on.append(ours, "two\n")).is(kit::error::writes_lost));
  CHECK(!r.on.is_open());
  CHECK(loaded(one, ours) == "one\n");
}

TEST_CASE("a file that is shorter after a failed flush is said, and not filled up") {
  unsigned said = 0;
  for (unsigned at = 1;; ++at) { // each request of the append once
    card one(prepared());
    card shorter = with_files({{ours, "o"}});
    rig r(one);
    REQUIRE(run(r.in, r.on.open()).ok());
    r.in.fail_at = at;
    r.in.unnoticed = &shorter;
    const auto out = run(r.in, r.on.append(ours, "two\n"));
    if (r.in.unnoticed != nullptr) // no request came after the one that failed, or none failed
      break;
    if (out.ok()) { // before it had seen the length
      CHECK(loaded(shorter, ours) == "otwo\n");
      continue;
    }
    ++said;
    CHECK(out.is(vtr::drive::error::changed));
    CHECK(!r.on.is_open());
    CHECK(loaded(shorter, ours) == "o");
  }
  CHECK(said != 0);
}

TEST_CASE("a file handle of volume() ends when a call had to mount again") {
  card one(prepared());
  unsigned ended = 0;
  for (unsigned at = 1; at < 12; ++at) {
    rig r(one);
    REQUIRE(run(r.in, r.on.open()).ok());
    auto file = run(r.in, r.on.volume().open("/other.txt", {.write = false}));
    REQUIRE(file.value->has_value());
    r.in.fail_at = at;
    REQUIRE(run(r.in, r.on.append(ours, "x")).ok());
    r.in.fail_at = 0;
    ended += r.on.last_repair().has_value();
    std::array<std::byte, 8> memory;
    const auto read = run(r.in, r.on.volume().read(**file.value, 0, lease::borrow(memory)));
    const auto& got = read.value->first;
    CHECK(got ? *got == 5 : got.error() == kit::error::invalid_argument);
    REQUIRE(run(r.in, r.on.close()).ok());
  }
  CHECK(ended > 0); // last_repair() tells of those that a call made, too
}

namespace {

// The tears that are drawn for each write. The address sanitizer sees the same calls cut at the
// same writes with a third of them, or the test takes over a minute; the other builds have all.
#if defined(__has_feature)
constexpr bool is_slow = __has_feature(address_sanitizer);
#elif defined(__SANITIZE_ADDRESS__)
constexpr bool is_slow = true;
#else
constexpr bool is_slow = false;
#endif
constexpr unsigned draws(unsigned of_all) { return is_slow ? of_all / 3 : of_all; }

// Whether load() said that the file's entry is damaged, as exFAT's is after a torn write.
bool hidden(std::string_view text) {
  return kit::is_exfat && text == describe(kit::error::corrupt);
}

// What was found after the cuts.
struct sweep {
  unsigned cuts = 0, old = 0, now = 0, only_beside = 0, hidden = 0;
};
// Cuts the power at each write of a keep() and an append(), and in the next try once more.
template <class rig>
sweep cut_everywhere(block::tear_shape shape, unsigned seeds) {
  sweep seen;
  for (unsigned at = 1, done = 0; !done; ++at)
    for (unsigned seed = 0; seed < seeds; ++seed) {
      card one(prepared());
      rig r(one);
      one.dev.cut_power_after_writes(at, {.seed = seed, .shape = shape});
      bool kept = false, appended = false;
      kept = run(r.in, r.on.keep(settings, "21 degrees\n")).ok();
      if (kept)
        appended = run(r.in, r.on.append(ours, "two\n")).ok();
      if (kept && appended && one.dev.powered()) {
        ++done;
        break;
      }
      ++seen.cuts;
      one.dev.power_on();

      const std::string found = loaded(one, settings);
      const std::string log = loaded(one, ours);
      const bool is_new = found == "21 degrees\n";
      CHECK(is_new || (!kept && found == "20 degrees\n"));
      const auto as_appended = [&](std::string_view text) {
        return text == "one\n" || (kept && text.starts_with("one\n") && text.size() <= 8);
      };
      CHECK(as_appended(log) || (kept && !appended && hidden(log)));
      if (appended)
        CHECK(log == "one\ntwo\n");
      seen.hidden += hidden(log);
      seen.now += is_new;
      seen.old += !is_new;
      bool there = false;
      for (const std::string& name : names_on(one))
        there |= name == settings.substr(1);
      seen.only_beside += !there;

      // Again, and the power goes once more.
      rig again(one);
      one.dev.cut_power_after_writes(1 + (at + seed) % 25, {.seed = seed + 1000, .shape = shape});
      const bool second = run(again.in, again.on.keep(settings, "22 degrees\n")).ok();
      one.dev.power_on();
      const std::string then = loaded(one, settings);
      CHECK(then == "22 degrees\n" || (!second && then == found));

      rig last(one);
      REQUIRE(run(last.in, last.on.keep(settings, "23 degrees\n")).ok());
      CHECK(loaded(one, settings) == "23 degrees\n");
      CHECK(as_appended(loaded(one, ours))); // the repair has brought it back
      CHECK(loaded(one, "/other.txt") == "other");
      bare_volume v(one);
      REQUIRE(v.mount(true));
      CHECK_EQ(v.faults(), 0u);
      // And nothing else is there: no part of a name (STATIO~1.NEW), no file beside.
      auto names = v.names();
      std::ranges::sort(names);
      CHECK(names == std::vector<std::string>{"other.txt", "station-7.csv", "station-7.txt"});
    }
  return seen;
}

} // namespace

namespace {
void check_cuts(sweep (*cut)(block::tear_shape, unsigned)) {
  for (const auto shape : {block::tear_shape::any, block::tear_shape::new_prefix}) {
    const sweep seen = cut(shape, draws(40));
    std::printf("%u cuts: old %u, new %u, only beside its name %u, hidden until a repair %u\n",
                seen.cuts, seen.old, seen.now, seen.only_beside, seen.hidden);
    CHECK(seen.cuts > draws(500));
    CHECK(seen.old > draws(100));
    CHECK(seen.now > draws(100));
    CHECK(seen.only_beside > draws(10));
    CHECK((is_slow || (seen.hidden > 0) == kit::is_exfat)); // one tear in some hundreds
  }
}
} // namespace

TEST_CASE("a power cut leaves the old settings or the new ones, and the lines before it") {
  check_cuts(cut_everywhere<rig>);
}

TEST_CASE("a power cut costs files that get a date no more than those without one") {
  check_cuts(cut_everywhere<dated_rig>);
}

// What a keep() that was cut off early left beside a file is not what a later append() had, when
// that is cut off too and hides the file's entry.
TEST_CASE("a file beside a file with bytes is never taken for it, whatever cuts an append()") {
  card start = with_files({{settings, "old"}, {beside(settings, "never kept"), "never kept"}});
  unsigned cuts = 0, torn = 0;
  for (unsigned at = 1, done = 0; !done; ++at)
    for (unsigned seed = 0; seed < draws(200); ++seed) {
      card one(start.bytes());
      rig r(one);
      one.dev.cut_power_after_writes(at, {.seed = seed, .shape = block::tear_shape::any});
      if (run(r.in, r.on.append(settings, "+")).ok() && one.dev.powered()) {
        ++done;
        break;
      }
      ++cuts;
      one.dev.power_on();
      const std::string found = loaded(one, settings);
      CHECK(found == "old" || found == "old+" || hidden(found));
      torn += hidden(found);
    }
  CHECK(cuts > draws(750));
  CHECK((is_slow || (torn > 0) == kit::is_exfat));
}

TEST_CASE("on a used card only a cut before the first line's name is saved asks for a person") {
  constexpr std::string_view log = "/gate.csv"; // not on the card yet
  for (const bool greeted : {false, true}) {    // whether an append(log, "") made it before
    unsigned cuts = 0, asked = 0, last_asked = 0;
    for (unsigned at = 1, done = 0; !done; ++at)
      for (unsigned seed = 0; seed < 40; ++seed) {
        card one(prepared());
        rig r(one, {.ours = log});
        if (greeted)
          REQUIRE(run(r.in, r.on.append(log, "")).ok());
        one.dev.cut_power_after_writes(at, {.seed = seed, .shape = block::tear_shape::any});
        if (run(r.in, r.on.append(log, "opened\n")).ok() && one.dev.powered()) {
          ++done;
          break;
        }
        ++cuts;
        one.dev.power_on();
        rig next(one, {.ours = log});
        const auto again = run(next.in, next.on.append(log, "opened again\n"));
        if (!again.ok()) {
          CHECK(again.is(drive_error::needs_repair));
          CHECK(!greeted);
          ++asked;
          last_asked = at;
          REQUIRE(run(next.in, next.on.repair()).ok());
          REQUIRE(run(next.in, next.on.append(log, "opened again\n")).ok());
        }
        CHECK(loaded(one, "/other.txt") == "other");
        CHECK(loaded(one, log).ends_with("opened again\n"));
      }
    std::printf("%u cuts, %u ask, the last at write %u\n", cuts, asked, last_asked);
    CHECK(cuts > 100);
    CHECK((asked > 0) == !greeted);
  }
}

TEST_CASE("a new file has its whole name after a power cut, or is not there") {
  // Its entry has 11 slots in two sectors. FAT's last one alone would be a file FIRSTD~1.TXT.
  const std::string name = "first day of the year" + std::string(100, '.') + "txt";
  unsigned there = 0, cuts = 0;
  for (unsigned at = 1, done = 0; !done; ++at)
    for (unsigned seed = 0; seed < draws(100); ++seed) {
      card one(prepared());
      rig r(one);
      one.dev.cut_power_after_writes(at, {.seed = seed, .shape = block::tear_shape::any});
      if (run(r.in, r.on.append("/" + name, "+")).ok() && one.dev.powered()) {
        ++done;
        break;
      }
      ++cuts;
      one.dev.power_on();
      rig after(one);
      REQUIRE(run(after.in, after.on.open()).ok());
      REQUIRE(run(after.in, after.on.close()).ok());
      const auto names = names_on(one);
      there += names.size() == 4;
      CHECK(names.size() == 3 || std::ranges::contains(names, name));
    }
  CHECK(there > draws(10));
  CHECK(cuts - there > draws(10));
}
