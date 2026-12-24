// Every operation, broken off at each of its steps: a coroutine frame refused, or a request
// that the device fails. What it leaves must not turn into another file's loss: no two names
// for one file while the volume takes writes, and a volume that says needs_repair() gets well
// by repair() without a remount.
#include "harness.hpp"

#include <vtr/allocators/testing/refuse_nth.hpp>

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace {
using namespace vtr;
using namespace vtr::exfat::testing;
using exfat::error;
using refused_frames::refuse_nth;
using volume_fs = fs<small_vol>;
using operation = std::function<exfat::result<void>(volume_fs&)>;

enum class fault { frame, frames, request, requests }; // the n-th alone, or it and all later
constexpr fault every_fault[] = {fault::frame, fault::frames, fault::request, fault::requests};
constexpr const char* name_of(fault f) {
  constexpr const char* names[] = {"frame", "frames from", "request", "requests from"};
  return names[static_cast<int>(f)];
}

// The requests of the operation under test: which one fails (from 1), and whether the later do.
long asked = 0, failing = 0;
bool later_too = false;
void fail_that_one(device& d) {
  ++asked;
  d.fail_next(asked == failing || (later_too && asked > failing) ? 1 : 0);
}

exfat::result<void> plain(const auto& r) {
  if (!r)
    return std::unexpected(r.error());
  return {};
}

bool completed = false; // the last broken_at()'s operation succeeded all the same

// Runs `op` with the fault at its step `n`, from 1; false when it has fewer steps.
bool broken_at(volume_fs& f, const operation& op, fault kind, std::size_t n) {
  bool reached = false;
  completed = false;
  const bool lasting = kind == fault::frames || kind == fault::requests;
  try {
    if (kind == fault::frame || kind == fault::frames) {
      const refuse_nth refusal(n, lasting ? refuse_nth::every_later : 1);
      struct at_end {
        const refuse_nth& from;
        bool& to;
        ~at_end() { to = from.refused() != 0; }
      } note{refusal, reached};
      completed = op(f).has_value();
    } else {
      asked = 0;
      failing = static_cast<long>(n);
      later_too = lasting;
      before_request = fail_that_one;
      completed = op(f).has_value();
    }
  } catch (const out_of_space&) {
  }
  if (before_request) {
    before_request = nullptr;
    f.drive.dev.fail_next(0);
    reached = asked > failing; // the last call was before the poll that ended it
  }
  return reached;
}

const auto kept = pattern(2, 5000), moved = pattern(1, 3000);

// /keep, and /d with /d/f (a chain) and others. In `full` /d has no room for another entry set, so
// that a new name makes it grow.
std::vector<std::byte> image(bool full) {
  disk d(small_blocks, false);
  REQUIRE(format(d, tiny_clusters()));
  volume_fs f(d);
  REQUIRE(f.mount());
  REQUIRE(f.mkdir("/d"));
  REQUIRE(f.put("/d/f", std::span(moved).first(1000)));
  REQUIRE(f.put("/keep", kept));
  auto h = f.open("/d/f");
  REQUIRE(h);
  REQUIRE(f.write(*h, 1000, std::span(moved).subspan(1000)));
  for (int i = 0; i < (full ? 4 : 2); ++i)
    REQUIRE(f.put("/d/x" + std::to_string(i), pattern(static_cast<std::uint32_t>(3 + i), 700)));
  REQUIRE(f.unmount());
  return d.media;
}

struct tally {
  int points = 0, repairs = 0, lost = 0, long_chains = 0;
  std::string trouble; // the first few steps that left something wrong
  void wrong(fault kind, std::size_t n, const std::string& what) {
    if (trouble.size() < 200)
      trouble += std::string(name_of(kind)) + " " + std::to_string(n) + ": " + what + "; ";
  }
};

// Breaks `op` off at each step in turn and looks at the volume, which goes on as an application's
// would: a repair if it asks for one, then another file.
void sweep(tally& t, const std::vector<std::byte>& start, fault kind, const operation& op,
           const std::function<bool(volume_fs&)>& intact = {}) {
  for (std::size_t n = 1;; ++n) {
    disk d(start, false);
    volume_fs f(d);
    REQUIRE(f.mount());
    if (!broken_at(f, op, kind, n))
      break;
    REQUIRE(n < 1000);
    ++t.points;
    if (f.vol.needs_repair()) {
      ++t.repairs;
      const auto refused = f.put("/after", kept);
      if (refused || refused.error() != error::needs_repair)
        t.wrong(kind, n, "written to before its repair");
      if (!f.repair())
        t.wrong(kind, n, "not repaired");
    }
    if (!f.put("/after", pattern(9, 2900)) || !f.sync())
      t.wrong(kind, n, "takes no file");
    auto r = f.check();
    t.lost += r.lost_clusters != 0;
    t.long_chains += r.size_mismatches != 0;
    r.lost_clusters = r.size_mismatches = 0;
    if (!r.clean())
      t.wrong(kind, n, "cross-links " + std::to_string(r.cross_links) + ", not clean");
    if (!same(f.get("/keep"), kept) || (intact && !intact(f)))
      t.wrong(kind, n, "another file's bytes");
    // What stays costs room alone, and a repair gives it back.
    if (!f.repair() || !f.check().clean() || !same(f.get("/keep"), kept) ||
        !same(f.get("/after"), pattern(9, 2900)) || (intact && !intact(f)))
      t.wrong(kind, n, "a repair does not make it clean");
  }
}

constexpr const char* other_name = "/d/another long name for it.dat";
exfat::result<void> rename_it(volume_fs& f) { return f.rename("/d/f", other_name); }

// Of the two names of a rename, one, with the file's bytes.
bool one_name(volume_fs& f) {
  const bool old = same(f.get("/d/f"), moved), now = same(f.get(other_name), moved);
  return old != now && !f.stat(old ? other_name : "/d/f");
}
} // namespace

TEST_CASE("exfat step: a rename broken off leaves no second name whose removal frees the file") {
  for (const bool full : {false, true}) {
    const auto start = image(full);
    for (const fault kind : every_fault) {
      std::string foreign;
      for (std::size_t n = 1;; ++n) {
        disk d(start, false);
        volume_fs f(d);
        REQUIRE(f.mount());
        if (!broken_at(f, rename_it, kind, n))
          break;
        if (f.vol.needs_repair())
          REQUIRE(f.repair());
        else // it happened whole or not at all
          CHECK_EQ(f.stat("/d/f").has_value(), !completed);
        // The application finds two names and removes one, then writes another file.
        const bool both = f.stat("/d/f") && f.stat(other_name);
        if (both)
          REQUIRE(f.remove(other_name));
        REQUIRE(f.put("/after", pattern(9, 2900)));
        const char* survivor = f.stat("/d/f") ? "/d/f" : other_name;
        if (!same(f.get(survivor), moved))
          foreign += std::to_string(n) + " ";
        CHECK(!both);
      }
      CHECK_EQ(name_of(kind) + (": " + foreign), name_of(kind) + std::string(": "));
    }
  }
}

TEST_CASE("exfat step: a file that grows after a rename was broken off survives a power cut in the "
          "next sync") {
  // /d/x1 has no chain and room behind it: under two names of two lengths, a repair could not say
  // which is right.
  const auto start = image(false);
  const auto had = pattern(4, 700);
  const operation to_the_root = [](volume_fs& f) { return f.rename("/d/x1", "/x1 has moved"); };
  int cuts = 0;
  for (const fault kind : every_fault)
    for (std::size_t n = 1;; ++n) {
      bool reached = false;
      for (std::uint64_t cut = 1;; ++cut) {
        disk d(start);
        {
          volume_fs f(d);
          REQUIRE(f.mount());
          reached = broken_at(f, to_the_root, kind, n);
          if (!reached)
            break;
          if (f.vol.needs_repair())
            REQUIRE(f.repair());
          auto h = f.open(f.stat("/d/x1") ? "/d/x1" : "/x1 has moved");
          REQUIRE(h);
          REQUIRE(f.write(*h, h->size, pattern(8, 900)));
          d.dev.cut_power_after_writes(cut, {.seed = cut * 31 + n});
          (void)f.sync();
        }
        if (d.dev.powered())
          break;
        ++cuts;
        d.dev.power_on();
        volume_fs f(d);
        REQUIRE(f.mount());
        CHECK(f.repair().has_value());
        CHECK(f.check().clean());
        const auto old = f.get("/d/x1"), now = f.get("/x1 has moved");
        CHECK(old.has_value() != now.has_value());
        const auto& got = old ? old : now;
        CHECK(got && got->size() >= had.size() && std::equal(had.begin(), had.end(), got->begin()));
      }
      if (!reached)
        break;
    }
  CHECK(cuts > 10);
}

TEST_CASE("exfat step: a mount broken off is not mounted, and the next one works") {
  const auto start = image(false);
  for (const fault kind : every_fault) {
    int found_dirty = 0;
    for (std::size_t n = 1;; ++n) {
      disk d(start, false);
      volume_fs f(d);
      if (!broken_at(f, [](volume_fs& v) { return v.mount(); }, kind, n))
        break;
      if (!f.vol.mounted())
        REQUIRE(f.mount());
      found_dirty += f.vol.needs_repair();
      if (f.vol.needs_repair())
        REQUIRE(f.repair());
      CHECK(same(f.get("/keep"), kept));
      CHECK(f.put("/after", kept));
      REQUIRE(f.unmount());
    }
    CHECK(found_dirty <= 2); // the mark is the last thing a mount writes
  }
}

TEST_CASE("exfat step: an operation broken off at any step costs no other file, and a repair "
          "without a remount makes the volume whole") {
  struct named {
    const char* name;
    operation op;
    std::function<bool(volume_fs&)> intact;
    bool gives_back = false; // after a failed request no cluster stays taken
  };
  const std::string longest = "/d/" + std::string(exfat::max_name_units, 'n'); // over two sectors
  const auto on_f = [](auto&& then) {
    return operation([then](volume_fs& f) -> exfat::result<void> {
      auto h = f.open("/d/f");
      if (!h)
        return plain(h);
      return then(f, *h);
    });
  };
  const auto begins = [](std::size_t bytes) { // /d/f still begins with what it had
    return [bytes](volume_fs& f) {
      auto got = f.get("/d/f");
      return got && got->size() >= bytes &&
             std::equal(got->begin(), got->begin() + static_cast<std::ptrdiff_t>(bytes),
                        moved.begin());
    };
  };
  const named ops[] = {
      {"create", [](volume_fs& f) { return plain(f.create("/d/a new file's name.txt")); },
       begins(3000), true},
      {"mkdir", [](volume_fs& f) { return plain(f.mkdir("/d/dir")); }, begins(3000), true},
      {"longest", [&](volume_fs& f) { return plain(f.mkdir(longest)); }, begins(3000), true},
      {"append", on_f([](volume_fs& f, exfat::file& h) {
         return plain(f.write(h, h.size, pattern(1, 2000)));
       }),
       begins(3000)},
      {"truncate", on_f([](volume_fs& f, exfat::file& h) { return f.truncate(h, 700); }),
       begins(700)},
      {"extend", on_f([](volume_fs& f, exfat::file& h) { return f.truncate(h, 9000); }),
       begins(3000)},
      {"rewrite",
       [](volume_fs& f) { return plain(f.open("/d/f", {.create = true, .truncate = true})); },
       {}},
      {"remove", [](volume_fs& f) { return f.remove("/d/f"); }, {}},
      {"rename", rename_it, one_name, true},
  };
  for (const bool full : {false, true}) {
    const auto start = image(full);
    for (const named& each : ops) {
      tally frames, requests;
      for (const fault kind : every_fault)
        sweep(kind == fault::frame || kind == fault::frames ? frames : requests, start, kind,
              each.op, each.intact);
      CHECK_EQ(std::string(each.name) + ": " + frames.trouble, std::string(each.name) + ": ");
      CHECK_EQ(std::string(each.name) + ": " + requests.trouble, std::string(each.name) + ": ");
      CHECK(requests.points > 1);
      // One: the device fails for good just when a cluster is to be given back.
      CHECK(!each.gives_back || requests.lost <= 1);
      for (const tally* t : {&frames, &requests})
        std::printf(
            "%-8s %s %-8s: %3d steps, %2d repairs, %2d with lost clusters, %2d long chains\n",
            each.name, full ? "full" : "room", t == &frames ? "frames" : "requests", t->points,
            t->repairs, t->lost, t->long_chains);
    }
  }
}
