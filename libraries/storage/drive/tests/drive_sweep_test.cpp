// drive: random calls on files with short and long names, in directories, broken off at a random
// request by a cut, a cut that tears a sector, or requests that fail; six times one after the other
// on the same card. A model says what each file may hold after it: nothing is lost but what the
// call that was broken off was about, and the file system's own check finds nothing wrong.
#include "kit.hpp"

#include <cstdio>
#include <map>
#include <set>

using namespace drive_tests;

namespace {

constexpr std::string_view ours = "/log.csv";
constexpr std::string_view files[] = {ours,
                                      "/SHORT.TXT",
                                      "/a rather long name of a file that takes slots.txt",
                                      "/logs/2026/a day in the month of may, all of it.txt",
                                      "/logs/2026/B.TXT",
                                      "/logs/été en Provence.txt",
                                      "/logs/2026/deeper than that/x",
                                      "/logs/settings of the garden.json"};
constexpr std::string_view directories[] = {"/logs", "/logs/2026", "/logs/2026/deeper than that",
                                            "/logs/2026/an empty one",
                                            "/Another directory/with one in it"};

// The same numbers for the same seed, on every compiler.
struct numbers {
  std::uint64_t state;
  std::uint64_t next() {
    std::uint64_t z = (state += 0x9e3779b97f4a7c15u);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return z ^ (z >> 31);
  }
  unsigned below(unsigned n) { return static_cast<unsigned>(next() % n); }
};

using contents = std::map<std::string_view, std::string>;
enum class call { none, append, keep, remove, directory, free };
enum class fault { cut, torn_cut, failed_requests };

// What was asked last.
struct step {
  call what = call::none;
  std::string_view path{};
  std::string bytes{};
};

// The file's bytes with a "=" before them, "" when there is none, or what load() threw.
std::string look(slot& in, test_drive& on, std::string_view path) {
  static std::vector<char> memory(400'000);
  const auto got = run(in, on.load(path, std::span(memory)));
  if (!got.ok())
    return got.text;
  return *got.value ? "=" + std::string(**got.value) : "";
}
std::string held(const contents& all, std::string_view path) {
  const auto found = all.find(path);
  return found == all.end() ? "" : "=" + found->second;
}

// Asks for one thing at random. Whether the drive did it; `is` has it then.
bool ask(numbers& random, slot& in, test_drive& on, contents& is, step& asked) {
  asked.path = files[random.below(std::size(files))];
  const unsigned most = random.below(4) == 0 ? 9000 : 60;
  const unsigned size = 1 + random.below(most);
  asked.bytes.assign(size, static_cast<char>('a' + random.below(26)));
  const unsigned kind = random.below(12);
  if (kind < 5) {
    asked.what = call::append;
    if (!run(in, on.append(asked.path, asked.bytes)).ok())
      return false;
    is[asked.path] += asked.bytes;
  } else if (kind < 8) {
    asked.what = call::keep;
    if (!run(in, on.keep(asked.path, asked.bytes)).ok())
      return false;
    is[asked.path] = asked.bytes;
  } else if (kind < 9) {
    asked.what = call::remove;
    const auto got = run(in, on.remove(asked.path));
    if (!got.ok())
      return false;
    CHECK_EQ(*got.value, is.erase(asked.path) != 0);
  } else if (kind < 11) {
    asked.what = call::directory;
    asked.path = directories[random.below(std::size(directories))];
    return run(in, on.make_directory(asked.path)).ok();
  } else {
    asked.what = call::free;
    return run(in, on.free_bytes()).ok();
  }
  return true;
}

// Whether the file of the call that was broken off may hold `now`.
bool may_hold(const step& broken, fault how, const std::string& before, const std::string& now) {
  const std::string base = before.empty() ? "=" : before;
  const std::string longer = base + broken.bytes;
  switch (broken.what) {
  case call::append: // a torn size can cost older bytes: README, "Known hazards"
    return how == fault::torn_cut || (now.starts_with(base) && longer.starts_with(now));
  case call::keep:
    return now == "=" + broken.bytes;
  case call::remove:
    return now.empty();
  default:
    return false;
  }
}

struct sweep {
  fault how;
  unsigned broken_off = 0, not_done = 0;
  std::set<call> kinds{}; // of the calls that were broken off

  // Calls until one is broken off, or fourteen. Gives that one, or none.
  step use(numbers& random, card& one, contents& is) {
    slot in;
    in.put(one);
    test_drive on(in, {.ours = ours});
    if (random.below(2) != 0)
      REQUIRE(run(in, on.open()).ok());
    if (how == fault::failed_requests) {
      in.fail_at = 1 + random.below(150);
      in.fail_count = 1 + random.below(8);
    } else {
      block::power_faults cut{.torn_blocks = how == fault::torn_cut};
      cut.seed = random.next();
      one.dev.cut_power_after_writes(1 + random.below(160), cut);
    }
    for (int left = 14; left > 0; --left) {
      step asked;
      const bool done = ask(random, in, on, is, asked);
      const bool hit = !one.dev.powered() || in.failed;
      not_done += !done && !hit; // its directory is missing
      if (hit && !done)
        return asked;
      if (!one.dev.powered())
        break; // the call was done, and only its unmount was not
    }
    return {};
  }

  // What is on the card afterwards: as a new drive reads it, which writes nothing, and repaired.
  void look_at(card& one, const step& broken, contents& is) {
    slot in;
    in.put(one);
    test_drive on(in, {.ours = ours});
    for (const std::string_view path : files)
      if (path != broken.path || broken.what == call::none)
        CHECK_EQ(look(in, on, path), held(is, path));
    CHECK_EQ(in.changes(), 0u);
    // Without the program's file a person has to say that the card is theirs.
    if (!is.contains(ours) || (broken.path == ours && broken.what == call::remove))
      CHECK(run(in, on.repair()).ok());
    CHECK(run(in, on.open()).ok());
    for (const std::string_view path : files) {
      const std::string before = held(is, path), now = look(in, on, path);
      if (now != before)
        CHECK(path == broken.path && may_hold(broken, how, before, now));
      is.erase(path);
      if (now.starts_with("="))
        is[path] = now.substr(1);
    }
    const auto free = run(in, on.free_bytes());
    CHECK(run(in, on.close()).ok());
    const auto again = run(in, on.free_bytes());
    REQUIRE(free.ok() && again.ok());
    CHECK_EQ(*free.value, *again.value);
    bare_volume whole(one);
    REQUIRE(whole.mount(true));
    CHECK_EQ(whole.faults(), 0u);
  }

  void go(unsigned rounds) {
    card shop;
    slot in;
    in.put(shop);
    test_drive first(in, {.ours = ours});
    REQUIRE(run(in, first.erase_and_format()).ok());
    for (unsigned round = 1; round <= rounds; ++round) {
      numbers random{round * 7919u};
      std::vector<std::byte> bytes = shop.bytes();
      contents is{{ours, ""}};
      for (int life = 0; life < 6; ++life) {
        card one(bytes);
        const step broken = use(random, one, is);
        one.dev.cut_power_after_writes(0, {});
        if (!one.dev.powered())
          one.dev.power_on();
        if (broken.what != call::none) {
          ++broken_off;
          kinds.insert(broken.what);
        }
        look_at(one, broken, is);
        bytes = one.bytes();
      }
    }
    std::printf("%u rounds: %u calls broken off, %u refused\n", rounds, broken_off, not_done);
    CHECK(broken_off > rounds); // of six in each
    CHECK(kinds.size() >= 4);
  }
};

constexpr unsigned rounds = 40;

} // namespace

TEST_CASE("random calls and a power cut lose nothing but the call that it hit") {
  sweep{.how = fault::cut}.go(rounds);
}
TEST_CASE("random calls and a cut that tears a sector lose no other file") {
  sweep{.how = fault::torn_cut}.go(rounds);
}
TEST_CASE("random calls and requests that fail lose nothing but the call that they hit") {
  sweep{.how = fault::failed_requests}.go(rounds);
}
