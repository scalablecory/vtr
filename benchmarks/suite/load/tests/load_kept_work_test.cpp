// What the shop's databases say of a run: whether they have what was answered, and whether the
// cache was asked as a real one is. And the file with the next cold session.
#include "../cold.hpp"
#include "../kept_work.hpp"
#include "../python.hpp"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>
#include <vtr/testing/testing.hpp>

namespace {

struct call_seen {
  std::uint64_t drawn = 0, right = 0;
};
// A run of a scenario of one call.
load::tally run_of(call_seen what) {
  load::tally out;
  out.calls.resize(1);
  out.calls[0].drawn = what.drawn;
  out.calls[0].right_in_all = what.right;
  return out;
}
constexpr std::uint64_t orders_before = 200'000, sessions_before = 210'000;
const load::shop_counts before = {.orders = orders_before,
                                  .lines = 3 * orders_before,
                                  .sessions = sessions_before,
                                  .sold = 0,
                                  .taken = 0,
                                  .misses = 0,
                                  .cold_file = {}};
// The counts after so many new orders, with three lines and five pieces each, and sessions.
load::shop_counts after(std::uint64_t orders, std::int64_t sessions = 0) {
  load::shop_counts out = before;
  out.orders += orders;
  out.lines += 3 * orders;
  out.sold = out.taken = static_cast<std::int64_t>(5 * orders);
  out.sessions = static_cast<std::uint64_t>(sessions_before + static_cast<std::uint64_t>(sessions));
  return out;
}
std::vector<std::string> wrong(std::string_view name, call_seen what,
                               const load::shop_counts& later) {
  const auto of = load::make_scenario({.name = std::string(name)});
  REQUIRE(of != nullptr);
  return load::not_kept(*of, run_of(what), before, later, 4);
}
bool has(std::string_view text, std::string_view part) {
  return text.find(part) != std::string_view::npos;
}

// A name in a folder that goes with it.
class own_folder {
public:
  own_folder() {
    std::string name = (std::filesystem::temp_directory_path() / "load-kept-XXXXXX").string();
    REQUIRE(::mkdtemp(name.data()) != nullptr);
    name_ = name;
  }
  own_folder(const own_folder&) = delete;
  own_folder& operator=(const own_folder&) = delete;
  ~own_folder() { std::filesystem::remove_all(name_); }
  std::string file(std::string_view name, std::string_view content) const {
    const std::filesystem::path out = name_ / name;
    std::ofstream(out, std::ios::binary) << content;
    return out.string();
  }

private:
  std::filesystem::path name_;
};

} // namespace

TEST_CASE("load: the database has to have each order that was answered, and none besides") {
  // 1,000 were drawn and 990 answered: the others may have been done.
  const call_seen seen{1000, 990};
  CHECK(wrong("buy", seen, after(990)).empty());
  CHECK(wrong("buy", seen, after(1000)).empty());
  CHECK(wrong("buy", seen, after(1004)).empty()); // under way at the first count
  const auto fewer = wrong("buy", seen, after(989));
  REQUIRE(fewer.size() == 1);
  CHECK_EQ(fewer[0], "it has 989 orders more than before, and by the answers it has to have at "
                     "least 990");
  const auto more = wrong("buy", seen, after(1005));
  REQUIRE(more.size() == 1);
  CHECK(has(more[0], "it has 1,005 orders more than before, and by the answers it has to have at "
                     "most 1,004"));
  CHECK_EQ(wrong("buy", seen, after(0)).size(), 1u); // a server that stores nothing
  // Who only reads leaves the tables alone.
  CHECK(wrong("orders", seen, after(0)).empty());
  CHECK_EQ(wrong("orders", seen, after(20)).size(), 1u);
}

TEST_CASE("load: an order in the database has its lines, and what it sold is gone from the stock") {
  const call_seen seen{100, 100};
  load::shop_counts later = after(100);
  later.lines -= 1;
  const auto lines = wrong("buy", seen, later);
  REQUIRE(lines.size() == 1);
  CHECK_EQ(lines[0], "its 100 new orders have 299 lines, not 3 each");
  later = after(100);
  later.taken = 0;
  const auto stock = wrong("buy", seen, later);
  REQUIRE(stock.size() == 1);
  CHECK_EQ(stock[0], "its new orders have 500 pieces, and 0 were taken from the stock");
}

TEST_CASE("load: the database has a session more for each sign-in, and one less for a sign-out") {
  const call_seen seen{100, 90};
  CHECK(wrong("login", seen, after(0, 90)).empty());
  CHECK(wrong("login", seen, after(0, 104)).empty());
  CHECK_EQ(wrong("login", seen, after(0, 105)).size(), 1u);
  CHECK_EQ(wrong("login", seen, after(0, 0)).size(), 1u);
  CHECK(wrong("logout", seen, after(0, -90)).empty());
  CHECK(wrong("logout", seen, after(0, -104)).empty());
  CHECK_EQ(wrong("logout", seen, after(0, -105)).size(), 1u);
  const auto kept = wrong("logout", seen, after(0, 0)); // a sign-out that does nothing
  REQUIRE(kept.size() == 1);
  CHECK_EQ(kept[0], "it has 0 sessions more than before, and by the answers it has to have at "
                    "most -86");
}

TEST_CASE("load: memcached is to miss the cold sessions, and little besides") {
  using runs = std::vector<load::cache_use>;
  const auto doubt = [](const runs& of, std::uint32_t seconds = 15) {
    return load::cache_doubt(of, seconds, 100);
  };
  CHECK_EQ(load::cache_text({.cold = 5012, .misses = 5003}),
           "memcached did not have the session of 5,003 requests, and 5,012 carried one that it "
           "cannot have.");
  CHECK_EQ(doubt({{50'000, 50'000}, {50'000, 49'500}}), "");
  CHECK_EQ(doubt({}), "");
  // They had been used before, or the cache is not asked.
  CHECK(has(doubt({{50'000, 0}}), "easier than it is to be"));
  CHECK(has(doubt({{50'000, 50'000}, {50'000, 40'000}}), "easier than it is to be"));
  // A server that puts nothing there misses each time, and one that does, each warm one at most.
  CHECK(has(doubt({{50'000, 1'000'000}}), "does not keep sessions in memcached"));
  CHECK_EQ(doubt({{50'000, 59'000}}), "");
  CHECK(has(doubt({{50'000, 70'000}}), "does not keep sessions in memcached"));
  CHECK_EQ(doubt({{50'000, 70'000}}, 300), ""); // the warm ones came anew twice
}

TEST_CASE("load: the file with the next cold session is counted up where all see it") {
  const own_folder own;
  // 7 and 1000, as Python's struct '=II' writes them.
  const std::string name = own.file("cold", std::string_view("\x07\0\0\0\xe8\x03\0\0", 8));
  {
    const load::cold_file one(name);
    const load::cold_file two(name);
    CHECK_EQ(one.line().next, 7u);
    CHECK_EQ(one.line().last, 1000u);
    one.line().next = 9;
    CHECK_EQ(two.line().next, 9u);
  }
  std::ifstream in(name, std::ios::binary);
  CHECK_EQ(in.get(), 9);

  for (const std::string& none : {own.file("short", "1234567"), own.file("long", "123456789"),
                                  std::string("/nowhere/cold")}) {
    std::string why;
    try {
      const load::cold_file file(none);
    } catch (const std::runtime_error& e) {
      why = e.what();
    }
    CHECK(has(why, "cannot be used: start benchmarks/suite/database.py again"));
  }
}

TEST_CASE("load: a script's answer is what it printed, and whether it ended well") {
  const own_folder own;
  const std::string script =
      own.file("one.py", "import sys\nprint('x' * 5000, *sys.argv[1:])\nsys.exit(len(sys.argv) - "
                         "2)\n");
  const load::script_answer good = load::ask_script(script, {"a b"});
  CHECK(good.good);
  CHECK_EQ(good.text, std::string(5000, 'x') + " a b");
  const load::script_answer bad = load::ask_script(script, {"a", "b"});
  CHECK(!bad.good);
  CHECK(bad.text.ends_with(" a b"));
}
