// What the shop's databases say of a run: whether they have what was answered, and whether the
// cache was asked as a real one is. And the file with the next cold session.
#include "../cold.hpp"
#include "../kept_work.hpp"
#include "../python.hpp"
#include "../result.hpp"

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
constexpr std::uint64_t buyer = 70; // of each order here
// A run of a scenario of one call.
load::tally run_of(call_seen what) {
  load::tally out;
  out.calls.resize(1);
  out.calls[0].drawn = what.drawn;
  out.calls[0].right_in_all = what.right;
  out.calls[0].customers_drawn = buyer * what.drawn;
  out.calls[0].customers_right = buyer * what.right;
  return out;
}
constexpr std::uint64_t orders_before = 200'000, sessions_before = 210'000;
// An earlier run went wrong in every way.
const load::shop_counts before = {.orders = orders_before,
                                  .lines = 3 * orders_before,
                                  .sessions = sessions_before,
                                  .sold = 11,
                                  .taken = 4,
                                  .bad_totals = 5,
                                  .bad_prices = 6,
                                  .customers = 700,
                                  .asked = 90,
                                  .stored = 40,
                                  .cold_file = {},
                                  .contract = {},
                                  .data = {},
                                  .began = {}};
// The counts after so many new orders, with three lines and five pieces each, and sessions.
load::shop_counts after(std::uint64_t orders, std::int64_t sessions = 0) {
  load::shop_counts out = before;
  out.orders += orders;
  out.lines += 3 * orders;
  out.sold += static_cast<std::int64_t>(5 * orders);
  out.taken += static_cast<std::int64_t>(5 * orders);
  out.customers += buyer * orders;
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
  later.taken = before.taken;
  const auto stock = wrong("buy", seen, later);
  REQUIRE(stock.size() == 1);
  CHECK_EQ(stock[0], "its 100 new orders have 500 pieces, and 0 were taken from the stock");
}

TEST_CASE("load: an order in the database is that of its customer, at the prices of the products") {
  const call_seen seen{100, 100};
  const auto one = [](std::uint64_t load::shop_counts::* which, std::uint64_t value,
                      call_seen of) -> std::string {
    load::shop_counts later = after(100);
    later.*which = value;
    const auto out = wrong("buy", of, later);
    return out.size() == 1 ? out[0] : std::to_string(out.size());
  };
  CHECK_EQ(one(&load::shop_counts::bad_totals, 8, seen),
           "3 of its 100 new orders have another total than their lines");
  CHECK_EQ(one(&load::shop_counts::bad_prices, 306, seen),
           "300 lines of its 100 new orders have another price than the product");
  // Four may be of the run before, and of any customer: from 7,000 to 47,000 altogether.
  const std::string others = "its 100 new orders are not those of the customers who sent them";
  CHECK_EQ(one(&load::shop_counts::customers, 700 + 6'999, seen), others);
  CHECK_EQ(one(&load::shop_counts::customers, 700 + 47'000, seen), "0");
  CHECK_EQ(one(&load::shop_counts::customers, 700 + 47'001, seen), others);
  // Of ten without an answer it is not known which were done.
  CHECK_EQ(one(&load::shop_counts::customers, 700 + 47'700, {110, 100}), "0");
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

namespace {

// A run of so many requests with a session, of which 5 in 100 are cold and all were answered. The
// cache got the cold ones and `renewed` others.
load::cache_use cached(std::uint64_t requests, std::uint64_t renewed = 0) {
  const std::uint64_t cold = requests / 20;
  return {.fresh = cold,
          .stored = cold + renewed,
          .asked = requests,
          .fresh_right = cold,
          .session_right = requests,
          .warm = requests - cold,
          .left_open = 0,
          .at_once = 100};
}
std::string doubt(const std::vector<load::cache_use>& runs, std::uint32_t seconds = 15) {
  return load::cache_doubt(runs, seconds);
}

} // namespace

TEST_CASE("load: a run's use of the cache is counted since the run began") {
  const auto of = load::make_scenario({.name = "browse-login"});
  REQUIRE(of != nullptr);
  load::tally run;
  run.calls.resize(of->calls().size());
  for (std::size_t i = 0; i < run.calls.size(); ++i) {
    run.calls[i].drawn = of->has_session(i) ? 100 : 7'000;
    run.calls[i].right_in_all = of->has_session(i) ? 90 : 6'000;
  }
  run.cold_sent = 12;
  run.cold_right = 11;
  load::shop_counts later = before;
  later.stored += 13;
  later.asked += 1000;
  const load::cache_use use = load::use_of_cache(*of, run, before, later, 3, 64);
  const std::uint64_t with_session = run.calls.size() - 1;
  // Each sign-in makes a session that is new too.
  CHECK_EQ(use.fresh, 7'012u);
  CHECK_EQ(use.fresh_right, 6'011u);
  CHECK_EQ(use.stored, 13u);
  CHECK_EQ(use.asked, 1000u);
  CHECK_EQ(use.session_right, 90 * with_session);
  CHECK_EQ(use.warm, 100 * with_session - 12);
  CHECK_EQ(use.left_open, 3u);
  CHECK_EQ(use.at_once, 64u);
}

TEST_CASE("load: memcached is to get the sessions that are new to it, and few besides") {
  CHECK_EQ(load::cache_text(std::vector<load::cache_use>{{.fresh = 5000, .stored = 5000},
                                                         {.fresh = 12, .stored = 3}}),
           "The server put 5,003 sessions into memcached, and 5,012 were new to it.");
  CHECK_EQ(doubt({}), "");
  CHECK_EQ(doubt({cached(1'000'000), cached(1'000'000)}), "");
  // One of them had been used before; one that got no right answer may have been.
  load::cache_use used = cached(1'000'000);
  --used.stored;
  CHECK(has(doubt({cached(1000), used}), "They had been used before"));
  --used.fresh_right;
  CHECK_EQ(doubt({used}), "");
  // One that was sent again, and one of the run before.
  used = cached(0);
  used.stored = 2;
  CHECK(has(doubt({used}), "were there and were gone again"));
  used.fresh = 1;
  used.left_open = 1;
  CHECK_EQ(doubt({used}), "");
}

TEST_CASE("load: a server that looks for sessions in its own memory is a doubt") {
  load::cache_use own = cached(1000);
  own.asked = 50;
  CHECK_EQ(doubt({own}), "It was asked for 50 sessions, and 1,000 requests with one were answered: "
                         "the server looks for them elsewhere, so its work was easier than it is "
                         "to be.");
  // With 100 under way at once so many questions may have been given up when memcached stood still.
  own.asked = 900;
  CHECK_EQ(doubt({own}), "");
  own.asked = 899;
  CHECK(has(doubt({own}), "asked for 899 sessions"));
}

TEST_CASE("load: a result tells no name of a computer and no query of an address") {
  using load::kept::address_to_keep;
  const auto to = [](std::string host, std::string path, bool secure = false) {
    load::target out;
    out.host = host;
    out.port = 8080;
    out.authority = (host.contains(':') ? "[" + host + "]" : host) + ":8080";
    out.path = std::move(path);
    out.secure = secure;
    return out;
  };
  CHECK_EQ(address_to_keep(to("127.0.0.1", "/a/b"), false), "http://127.0.0.1:8080/a/b");
  CHECK_EQ(address_to_keep(to("127.0.0.1", "/a?key=sesame"), true), "http://127.0.0.1:8080/a?...");
  CHECK_EQ(address_to_keep(to("localhost", "/", true), true), "https://localhost:8080/");
  CHECK_EQ(address_to_keep(to("::1", "/"), true), "http://[::1]:8080/");
  CHECK_EQ(address_to_keep(to("anns-computer", "/"), true), "http://localhost:8080/");
  CHECK_EQ(address_to_keep(to("anns-computer", "/a", true), false), "https://another computer/a");
  CHECK_EQ(address_to_keep(to("192.0.2.7", "/?"), false), "http://another computer/?...");
}

TEST_CASE("load: runs with a wrong answer, or work that the databases do not have, have failed") {
  load::options what;
  const auto failed = [&what](const load::tally& one, const load::server_use& use) {
    return load::kept::of(what, 1, std::vector{one}, use, "", {}).failed;
  };
  CHECK(!failed({}, {}));
  load::tally wrong_one;
  wrong_one.wrong_status = 1;
  CHECK(failed(wrong_one, {}));
  load::server_use use;
  use.cache_doubt = "It was asked for 0 sessions.";
  CHECK(failed({}, use));
  use = {};
  use.not_kept.emplace_back("it has 0 orders");
  CHECK(failed({}, use));
}

TEST_CASE("load: a result has what the databases used in each run, and who was full") {
  load::options what;
  what.runs = 2;
  load::server_use use{
      .name = "shop", .processors = 4, .shares = {0.5, 0.6}, .busiest = {0.6, 0.6}};
  use.databases_processors = 2;
  const std::vector<load::tally> runs(2);
  load::kept::load_runs its = load::kept::of(what, 1, runs, use, "", {});
  CHECK_EQ(its.full, "elsewhere");
  CHECK(!its.runs[0].databases_share);
  use.databases_shares = {0.9, 0.95};
  its = load::kept::of(what, 1, runs, use, "", {});
  CHECK_EQ(its.full, "databases");
  CHECK_EQ(its.runs[1].databases_share.value_or(0), 0.95);
  CHECK(!its.runs[1].databases_busiest_thread);
  use.databases_busiest = {0.7, 0.8};
  its = load::kept::of(what, 1, runs, use, "", {});
  CHECK_EQ(its.runs[1].databases_busiest_thread.value_or(0), 0.8);
  CHECK_EQ(load::kept::of(what, 1, {}, use, "", {}).full, ""); // no run was made
}

TEST_CASE("load: a result has how long each core of a machine computed, when there is a share") {
  load::options what;
  what.runs = 2;
  load::server_use use{.name = "the machine", .processors = 2, .shares = {0.4, 0.5}};
  use.busiest = {0.6, 0.7};
  use.cores = {{0.2, 0.6}, {0.7, 0.3}};
  const std::vector<load::tally> runs(2);
  load::kept::load_runs its = load::kept::of(what, 1, runs, use, "", {});
  REQUIRE(its.runs[0].server_cores.size() == 2 && its.runs[1].server_cores.size() == 2);
  CHECK_EQ(its.runs[0].server_cores[1], 0.6);
  CHECK_EQ(its.runs[1].server_cores[0], 0.7);
  CHECK(!its.runs[0].server_did);
  use.did = {{0.5, {.frames_between_cores = 3, .cores = {{.connections = 7}}}}};
  its = load::kept::of(what, 1, runs, use, "", {});
  CHECK(!its.runs[0].server_did); // of one run of two: nobody knows of which
  use.did.push_back({0.25, {.frames_between_cores = 4, .cores = {{.connections = 8}}}});
  its = load::kept::of(what, 1, runs, use, "", {});
  REQUIRE(its.runs[1].server_did.has_value());
  CHECK_EQ(its.runs[1].server_did->seconds, 0.25);
  CHECK_EQ(its.runs[1].server_did->frames_between_cores, 4u);
  REQUIRE(its.runs[1].server_did->cores.size() == 1);
  CHECK_EQ(its.runs[1].server_did->cores[0].connections, 8u);
  use.shares.clear(); // the server ended, or is another one
  its = load::kept::of(what, 1, runs, use, "", {});
  CHECK(its.runs[0].server_cores.empty());
  CHECK(!its.runs[1].server_did);
}

TEST_CASE("load: a result has the lowest and the highest port of all threads' connections") {
  load::tally one, other;
  CHECK(!load::kept::of({}, 1, {&one, 1}, {}, "", {}).runs[0].first_port);
  one.ports.add({50'000, 50'003});
  other.ports.add({49'990, 50'001});
  one.add(other);
  one.add(load::tally{}); // had none
  const load::kept::run its = load::kept::of({}, 1, {&one, 1}, {}, "", {}).runs[0];
  CHECK_EQ(its.first_port.value_or(0), 49'990);
  CHECK_EQ(its.last_port.value_or(0), 50'003);
}

TEST_CASE("load: a result has for each piece how long the server and the tool stood in line") {
  load::options what;
  std::vector<load::tally> runs(1);
  runs[0].pieces.resize(2);
  load::server_use use;
  use.courses.resize(1);
  use.courses[0].server = true;
  use.courses[0].looks.resize(2);
  use.courses[0].looks[1].in_line = 0.3;
  use.courses[0].looks[1].tool_in_line = 0.4;
  load::kept::load_runs its = load::kept::of(what, 1, runs, use, "", {});
  REQUIRE(its.runs[0].course.size() == 2);
  CHECK(!its.runs[0].course[1].server_in_line); // a system that does not tell it
  CHECK(!its.runs[0].course[1].tool_in_line);
  use.courses[0].lines = true;
  its = load::kept::of(what, 1, runs, use, "", {});
  REQUIRE(its.runs[0].course.size() == 2);
  CHECK_EQ(its.runs[0].course[1].server_in_line.value_or(0), 0.3);
  CHECK_EQ(its.runs[0].course[1].tool_in_line.value_or(0), 0.4);
}

TEST_CASE("load: what a run made larger in the databases is told") {
  load::shop_counts first, then;
  first.bytes = 83'000'000;
  first.log_bytes = 5'000'000;
  then.bytes = 95'000'000;
  then.log_bytes = 50'100'000;
  CHECK_EQ(load::growth_text(first, then),
           "The shop's tables grew by 12.0 MB, to 95.0 MB, and PostgreSQL wrote 45.1 MB of its "
           "log.");
  then.bytes = 80'000'000; // a vacuum gave some back
  CHECK(has(load::growth_text(first, then), "grew by 0.00 KB, to 80.0 MB"));
}

TEST_CASE("load: a server whose sessions do not stay in memcached is a doubt") {
  // Of 950,000 warm ones each of the 10,000 was asked for: it ends there once at most in 150
  // seconds.
  CHECK_EQ(doubt({cached(1'000'000, 10'000)}), "");
  CHECK(has(doubt({cached(1'000'000, 10'200)}), "were there and were gone again"));
  CHECK_EQ(doubt({cached(1'000'000, 20'000)}, 150), "");
  CHECK(has(doubt({cached(1'000'000, 950'000)}, 1000), "were there and were gone again"));
  // 1,900 draws of 10,000 are 1,730 different ones on average, so a small run shows it too.
  CHECK_EQ(doubt({cached(2000, 1730)}), "");
  CHECK(has(doubt({cached(2000, 1900)}), "were there and were gone again"));
  // With many at once the same session is asked for again before it is there.
  load::cache_use crowd = cached(2000, 1900);
  crowd.at_once = 1000;
  CHECK_EQ(doubt({crowd}), "");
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
