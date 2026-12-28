// Every operation, broken off at each of its steps: a coroutine frame refused, or a request
// that the device fails. What it leaves costs room at most: no file reads another's bytes, the
// volume goes on, and a repair without a remount gives the room back.
#include "harness.hpp"

#include <vtr/allocators/testing/refuse_nth.hpp>

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace {
using namespace vtr;
using namespace vtr::fat::testing;
using refused_frames::refuse_nth;
using volume_fs = fs<small_vol>;
using operation = std::function<fat::result<void>(volume_fs&)>;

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

fat::result<void> plain(const auto& r) {
  if (!r)
    return std::unexpected(r.error());
  return {};
}

// Runs `op` with the fault at its step `n`, from 1; false when it has fewer steps.
bool broken_at(volume_fs& f, const operation& op, fault kind, std::size_t n) {
  bool reached = false;
  const bool lasting = kind == fault::frames || kind == fault::requests;
  try {
    if (kind == fault::frame || kind == fault::frames) {
      const refuse_nth refusal(n, lasting ? refuse_nth::every_later : 1);
      struct at_end {
        const refuse_nth& from;
        bool& to;
        ~at_end() { to = from.refused() != 0; }
      } note{refusal, reached};
      (void)op(f);
    } else {
      asked = 0;
      failing = static_cast<long>(n);
      later_too = lasting;
      before_request = fail_that_one;
      (void)op(f);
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

const auto kept = pattern(2, 5000), first = pattern(1, 3000);

// /keep, and /d with /d/f and so many others that a new long name makes the directory grow. Of
// FAT32 the smallest with 512-byte clusters.
std::vector<std::byte> image(bool fat32) {
  disk d(fat32 ? fat32_blocks : fat16_blocks, false);
  REQUIRE(format(d, fat32 ? fat32_options() : fat::format_options{}));
  volume_fs f(d);
  REQUIRE(f.mount());
  REQUIRE(f.mkdir("/d"));
  REQUIRE(f.put("/d/f", first));
  REQUIRE(f.put("/keep", kept));
  for (int i = 0; i < 11; ++i)
    REQUIRE(f.put("/d/x" + std::to_string(i), pattern(static_cast<std::uint32_t>(3 + i), 700)));
  REQUIRE(f.unmount());
  return d.media;
}

bool repaired(volume_fs& f) {
  std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
  return wait(f.drive.dev, fat::repair(f.vol, std::span(bits))).has_value();
}
} // namespace

TEST_CASE("fat step: a mount broken off is not mounted, and the next one works") {
  for (const bool fat32 : {false, true}) {
    const auto start = image(fat32);
    disk d(start, false);
    for (const fault kind : every_fault) {
      int found_dirty = 0;
      for (std::size_t n = 1;; ++n) {
        volume_fs f(d);
        if (!broken_at(f, [](volume_fs& v) { return v.mount(); }, kind, n)) {
          REQUIRE(f.unmount());
          break;
        }
        if (f.vol.geometry().from_backup && f.vol.mounted()) {
          CHECK(!repaired(f)); // sector 0 can be read now: a new mount is to look at it
          REQUIRE(f.unmount());
        }
        if (!f.vol.mounted())
          REQUIRE(f.mount());
        found_dirty += f.vol.needs_repair();
        if (f.vol.needs_repair())
          REQUIRE(repaired(f));
        CHECK(same(f.get("/keep"), kept));
        CHECK(f.put("/after", kept));
        REQUIRE(f.unmount());
      }
      // The mark, in each FAT, is the last thing a mount writes. The mark or the note of free
      // space that could not be read: nothing is written before a repair either.
      CHECK(found_dirty <= 6);
    }
  }
}

TEST_CASE("fat step: an operation broken off at any step costs no other file, and a repair without "
          "a remount gives the room back") {
  struct named {
    const char* name;
    operation op;
    std::size_t begins;       // how many of /d/f's bytes it leaves
    const char* to = nullptr; // a rename: its other name
  };
  const auto on_f = [](auto&& then) {
    return operation([then](volume_fs& f) -> fat::result<void> {
      auto h = f.open("/d/f");
      if (!h)
        return plain(h);
      return then(f, *h);
    });
  };
  const named ops[] = {
      {"create", [](volume_fs& f) { return plain(f.create("/d/a new file's name.txt")); }, 3000},
      {"whole",
       [](volume_fs& f) { return wait(f.drive.dev, f.vol.create("/d/a new file's name.txt")); },
       3000},
      {"mkdir", [](volume_fs& f) { return plain(f.mkdir("/d/dir")); }, 3000},
      {"append",
       on_f([](volume_fs& f, fat::file& h) { return plain(f.write(h, h.size, pattern(1, 2000))); }),
       3000},
      {"truncate", on_f([](volume_fs& f, fat::file& h) { return f.truncate(h, 700); }), 700},
      {"extend", on_f([](volume_fs& f, fat::file& h) { return f.truncate(h, 9000); }), 3000},
      {"rewrite",
       [](volume_fs& f) { return plain(f.open("/d/f", {.create = true, .truncate = true})); }, 0},
      {"remove", [](volume_fs& f) { return f.remove("/d/f"); }, 0},
      {"rename", [](volume_fs& f) { return f.rename("/d/f", "/d/a longer name.txt"); }, 3000,
       "/d/a longer name.txt"},
      {"move", [](volume_fs& f) { return f.rename("/d/f", "/another place for it"); }, 3000,
       "/another place for it"},
  };
  const auto start = image(false);
  for (const named& each : ops) {
    const auto intact = [&](volume_fs& f) {
      if (!same(f.get("/keep"), kept))
        return false;
      auto got = f.get("/d/f");
      if (each.to != nullptr) { // one name has the bytes; the other is no file, or an empty one
        const auto moved = f.get(each.to);
        if (moved && !moved->empty() && got && !got->empty())
          return false;
        if (moved && !moved->empty())
          got = moved;
      }
      return each.begins == 0 ||
             (got && got->size() >= each.begins &&
              std::equal(got->begin(), got->begin() + static_cast<std::ptrdiff_t>(each.begins),
                         first.begin()));
    };
    std::string trouble;
    for (const fault kind : every_fault) {
      int points = 0, lost = 0, long_chains = 0, repairs = 0;
      for (std::size_t n = 1;; ++n) {
        disk d(start, false);
        volume_fs f(d);
        REQUIRE(f.mount());
        if (!broken_at(f, each.op, kind, n))
          break;
        REQUIRE(n < 1000);
        ++points;
        const auto wrong = [&](const char* what) {
          if (trouble.size() < 200)
            trouble += std::string(name_of(kind)) + " " + std::to_string(n) + ": " + what + "; ";
        };
        if (each.to != nullptr && f.vol.needs_repair()) {
          ++repairs;
          const auto refused = f.put("/after", kept);
          if (refused || refused.error() != fat::error::needs_repair || !repaired(f))
            wrong("no repair");
        }
        if (f.vol.needs_repair() || !f.put("/after", pattern(9, 2900)) || !f.sync())
          wrong("takes no file");
        auto r = f.check();
        lost += r.lost_clusters != 0;
        long_chains += r.size_mismatches != 0;
        r.lost_clusters = r.size_mismatches = 0;
        if (!r.clean())
          wrong("not clean");
        if (!intact(f))
          wrong("another file's bytes");
        if (!repaired(f) || !f.check().clean() || !intact(f) ||
            !same(f.get("/after"), pattern(9, 2900)))
          wrong("a repair does not make it clean");
      }
      CHECK(points > 1);
      CHECK((repairs <= 4 ||
             repairs < points / 2)); // a rename that did not get to its second name is taken back
      std::printf("%-8s %-13s: %3d steps, %2d with lost clusters, %2d long chains, %d repairs\n",
                  each.name, name_of(kind), points, lost, long_chains, repairs);
    }
    CHECK_EQ(std::string(each.name) + ": " + trouble, std::string(each.name) + ": ");
  }
}
