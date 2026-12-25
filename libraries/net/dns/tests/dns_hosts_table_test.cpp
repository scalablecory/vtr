// A long hosts file's table (vtr/dns/hosts_table.hpp) against the plain search, and the file
// that a resolver follows (vtr/dns/followed_hosts.hpp).
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vtr/dns/followed_hosts.hpp>
#include <vtr/dns/hosts_table.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using dns::family;
using dns::hosts_table;
using dns::status;

namespace {

// Every operator new of this program: how many there were, and which one fails (0: none).
std::size_t allocations = 0, fails_at = 0;

} // namespace

void* operator new(std::size_t size) {
  if (++allocations == fails_at)
    throw std::bad_alloc();
  if (void* const made = std::malloc(size))
    return made;
  throw std::bad_alloc();
}
void operator delete(void* at) noexcept { std::free(at); }
void operator delete(void* at, std::size_t) noexcept { std::free(at); }

namespace {

constexpr random::key secret{0x0123456789abcdef, 0xfedcba9876543210};

std::size_t make_ready(hosts_table& table) {
  std::size_t steps = 0;
  for (; !table.ready(); ++steps)
    table.step();
  return steps;
}
hosts_table table_of(std::string text) {
  hosts_table made(std::move(text), secret);
  make_ready(made);
  return made;
}

bool same(const dns::result& a, const dns::result& b) {
  return a.code == b.code && a.type == b.type && a.count == b.count && a.addresses == b.addresses;
}
// Whether the table says of `name` what the plain search says of the text.
bool agrees(const hosts_table& table, std::string_view text, std::string_view name) {
  return std::ranges::all_of(std::array{family::ipv4, family::ipv6}, [&](family kind) {
    return same(table.find(name, kind), dns::find_in_hosts(text, name, kind));
  });
}

// A blocking list with one line of ours at its end.
std::string blocking_list(int lines) {
  std::string text = "127.0.0.1 localhost\n";
  for (int i = 0; i < lines; ++i)
    text += "0.0.0.0 tracker" + std::to_string(i) + ".example\n";
  return text + "192.0.2.77 printer.office printer\n";
}
// Longer than what is searched whole, by a comment.
std::string made_long(std::string_view text) {
  return std::string(text) + "\n#" + std::string(hosts_table::searched_whole, 'x');
}

// What a followed_hosts reads here: a text, in parts of any size, and a failure at a place.
struct text_file {
  struct identity {
    std::uint64_t size = 0;
    int number = 0;
  };
  identity was{};
  std::string text{};
  std::size_t part = 1000, fails_after = ~std::size_t{0}, at = 0;

  std::size_t read(std::span<char> into) {
    if (at >= fails_after)
      raise<io_failure>(dns::files_error::hosts_unreadable);
    const std::size_t size = std::min({part, into.size(), text.size() - at});
    std::memcpy(into.data(), text.data() + at, size);
    at += size;
    return size;
  }
};
text_file file_of(int number, std::string text) {
  return {.was = {.size = text.size(), .number = number}, .text = std::move(text)};
}

using followed = dns::followed_hosts<text_file>;
using dns::hosts_step;
// A program with a short file has its text, which file it is, and one pointer.
static_assert(sizeof(followed) <=
              sizeof(std::string) + sizeof(text_file::identity) + sizeof(void*));

void load(followed& hosts) {
  while (hosts.loading())
    hosts.step();
}
template <class Kind>
bool throws(const auto& call, dns::files_error code) {
  try {
    call();
  } catch (const Kind& e) {
    return e.is(code);
  }
  return false;
}
bool has(const followed& hosts, std::string_view name) {
  return hosts.find(name, family::ipv4).code == status::ok;
}

} // namespace

TEST_CASE("dns hosts table: it says of each name of a long list what the plain search says") {
  const std::string text = blocking_list(3000);
  const hosts_table table = table_of(text);
  for (const char* name :
       {"localhost", "printer", "PRINTER.office.", "tracker0.example", "tracker1499.example",
        "tracker2999.example", "tracker3000.example", "tracker", "example", "192.0.2.77", "", "."})
    CHECK(agrees(table, text, name));
  CHECK(table.find("printer", family::ipv4).code == status::ok);
  CHECK(table.find("printer", family::ipv6).code == status::no_data);
  CHECK(table.find("tracker", family::ipv4).code == status::no_such_name);
}

TEST_CASE("dns hosts table: any text, cut by its steps anywhere, is read as the plain search "
          "reads it") {
  constexpr std::string_view pieces[] = {
      "10.0.0.1", "10.0.0.2", "10.0.0.3", "10.0.0.4",    "10.0.0.5", "::1", "2001:db8::7",
      "1.2.3",    " ",        " ",        " ",           "\t",       "\r",  "\n",
      "\n",       "\n",       "#",        "a",           "b",        "A",   "a.",
      "ab",       ".",        "b.a",      "\n10.0.0.6 ", "\n::2 ",
  };
  std::mt19937 any(20261225);
  for (int round = 0; round < 300; ++round) {
    std::string text(any() % 3 == 0 ? 0 : hosts_table::step_bytes - 100, '#');
    for (int i = 0; i < 400; ++i) {
      text += pieces[any() % std::size(pieces)];
      if (any() % 200 == 0)
        text += std::string(250 + any() % 12, 'a'); // about the longest that a name may be
    }
    text = made_long(text);
    const hosts_table table = table_of(text);
    for (const char* name : {"a", "b", "ab", "b.a", "aa", "10.0.0.1"})
      REQUIRE(agrees(table, text, name));
    for (const std::size_t size : {250, 251, 252, 253, 254, 255})
      REQUIRE(agrees(table, text, std::string(size, 'a')));
  }
}

TEST_CASE("dns hosts table: the lines of a name add up in their order, four of a family at most") {
  std::string text;
  for (int i = 0; i < 20'000; ++i)
    text += "192.0.2." + std::to_string(i % 7 + 1) + " many\n2001:db8::" + std::to_string(i % 7) +
            " Many.\n";
  // A table with a place for each of them has 20,000 to go past for the last one: minutes.
  REQUIRE(testing::holds_in_child([&] { return table_of(text).ready(); }, 10));
  const hosts_table table = table_of(text);
  CHECK(agrees(table, text, "many"));
  const dns::result found = table.find("many", family::ipv4);
  REQUIRE(found.count == 4);
  for (std::size_t i = 0; i < 4; ++i)
    CHECK_EQ(found.v4(i).value, 0xc0000201u + i);
}

TEST_CASE("dns hosts table: a line of megabytes and a file without a name are gone through too") {
  const std::string line = "192.0.2.1 first " + std::string(100'000, 'x') + " last";
  CHECK(agrees(table_of(line), line, "last"));
  CHECK(table_of(line).find("last", family::ipv4).code == status::ok);
  const std::string comment = "192.0.2.1 first #" + std::string(100'000, 'x') + " last";
  CHECK(table_of(comment).find("last", family::ipv4).code == status::no_such_name);
}

TEST_CASE("dns hosts table: a long text without an address needs no table") {
  std::string text;
  while (text.size() <= hosts_table::searched_whole)
    text += "nobody printer\n";
  const std::size_t before = allocations;
  hosts_table table(std::move(text), secret);
  make_ready(table);
  CHECK_EQ(allocations, before);
  CHECK(table.find("printer", family::ipv4).code == status::no_such_name);
}

TEST_CASE("dns hosts table: every name is found, whatever the secret puts at the table's end") {
  std::string text;
  for (int i = 0; i < 511; ++i)
    text += "192.0.2." + std::to_string(i % 250) + " name" + std::to_string(i) + "\n";
  for (std::uint64_t i = 0; i < 60; ++i) {
    hosts_table table(text, random::key{i, 1});
    make_ready(table);
    for (int name = 0; name < 511; ++name)
      REQUIRE(table.find("name" + std::to_string(name), family::ipv4).v4(0).value ==
              0xc0000200u + static_cast<unsigned>(name % 250));
  }
}

TEST_CASE("dns hosts table: a short text is ready at once, without memory of its own") {
  std::string text = "192.0.2.77 printer\n#";
  text.resize(hosts_table::searched_whole, 'x');
  std::string longer = text + 'x';
  const std::size_t before = allocations;
  hosts_table table(std::move(text), secret);
  CHECK(table.ready());
  CHECK(table.find("printer", family::ipv4).code == status::ok);
  table.step(); // nothing to do
  CHECK_EQ(allocations, before);
  CHECK(!hosts_table(std::move(longer), secret).ready());
  CHECK(hosts_table().ready());
  CHECK(hosts_table().find("printer", family::ipv4).code == status::no_such_name);
}

TEST_CASE("dns hosts table: no step is long: it reads 16 KiB, takes 256 names or makes four "
          "pieces") {
  const std::string text = blocking_list(20'000);
  hosts_table table(text, secret);
  std::size_t most = 0, steps = 0;
  for (; !table.ready(); ++steps) {
    const std::size_t before = allocations;
    table.step();
    most = std::max(most, allocations - before);
  }
  CHECK_EQ(most, 4u);
  const std::size_t names = 20'003, reading = text.size() / hosts_table::step_bytes;
  CHECK(steps >= reading + names / hosts_table::names_a_step);
  // Few names in much text: then the text is what a step's length goes by.
  const std::string comments(1 << 20, '#');
  hosts_table empty(comments + "\n10.0.0.1 a", secret);
  CHECK(make_ready(empty) >= 2 * comments.size() / hosts_table::step_bytes);
}

TEST_CASE("dns hosts table: a step without memory may be tried again") {
  const std::string text = blocking_list(3000);
  std::size_t failures = 0;
  for (std::size_t nth = 1; nth < 40; ++nth) {
    hosts_table table(text, secret);
    fails_at = allocations + nth;
    while (!table.ready()) {
      try {
        table.step();
      } catch (const std::bad_alloc&) {
        ++failures;
      }
    }
    fails_at = 0;
    CHECK(agrees(table, text, "printer"));
    CHECK(agrees(table, text, "tracker2999.example"));
  }
  CHECK(failures > 10);
}

TEST_CASE("dns followed hosts: the old names hold until the new file is read and gone through") {
  followed hosts;
  CHECK(!hosts.loading());
  CHECK(!has(hosts, "old"));
  hosts.take(file_of(1, "192.0.2.1 old\n"), secret);
  CHECK(!hosts.loading());
  CHECK(has(hosts, "old"));
  hosts.begin(file_of(2, blocking_list(3000)), secret);
  std::size_t ends = 0, steps = 0;
  for (; hosts.loading(); ++steps) {
    CHECK(hosts.has_newer());
    CHECK(has(hosts, "old"));
    CHECK(hosts.was().number == 1);
    ends += hosts.step() == hosts_step::read ? 1 : 0;
  }
  CHECK_EQ(ends, 1u);
  CHECK(steps > 10);
  CHECK(!hosts.has_newer());
  CHECK(hosts.was().number == 2);
  CHECK(has(hosts, "printer"));
  CHECK(!has(hosts, "old"));

  // From a long one to a short one, and back.
  hosts.begin(file_of(3, "192.0.2.1 old\n"), secret);
  CHECK(has(hosts, "printer"));
  CHECK(hosts.step() == hosts_step::read);
  CHECK(!hosts.loading());
  CHECK(hosts.was().number == 3);
  CHECK(has(hosts, "old"));
  CHECK(!has(hosts, "printer"));
  hosts.take(file_of(4, blocking_list(3000)), secret);
  load(hosts);
  CHECK(has(hosts, "printer"));
  CHECK(!has(hosts, "old"));
}

TEST_CASE("dns followed hosts: a long file without memory for its table is searched whole, and "
          "has its table once there is memory") {
  const std::string text = blocking_list(3000);
  std::size_t refused = 0;
  for (std::size_t nth = 1; nth < 40; ++nth) {
    followed hosts;
    hosts.take(file_of(1, "192.0.2.1 old\n"), secret);
    hosts.take(file_of(2, text), secret); // read, with its table still to be made
    fails_at = allocations + nth;
    hosts_step how = hosts_step::done;
    while (hosts.loading() && how == hosts_step::done)
      how = hosts.step();
    fails_at = 0;
    CHECK(has(hosts, "printer"));
    CHECK(!has(hosts, "old"));
    CHECK(hosts.was().number == 2);
    CHECK(!hosts.has_newer()); // so that a file newer than this one is looked for
    if (how == hosts_step::no_memory) {
      ++refused;
      CHECK(hosts.loading());
      if (nth % 2 == 0) { // a newer one, that cannot be read, leaves it as it is
        text_file bad = file_of(3, text);
        bad.fails_after = 0;
        hosts.begin(bad, secret);
        CHECK(throws<io_failure>([&] { hosts.step(); }, dns::files_error::hosts_unreadable));
        hosts.give_up();
        CHECK(has(hosts, "printer"));
      }
      load(hosts);
      CHECK(has(hosts, "printer"));
      CHECK(has(hosts, "tracker2999.example"));
      CHECK(!has(hosts, "tracker3000.example"));
    }
  }
  CHECK(refused > 10);
}

TEST_CASE("dns followed hosts: without memory to read a file the old names stay") {
  std::size_t refused = 0;
  for (const bool old_is_long : {false, true})
    for (const bool now : {false, true})
      for (std::size_t nth = 1; nth < 4; ++nth) {
        followed hosts;
        hosts.take(file_of(1, old_is_long ? blocking_list(3000) : "192.0.2.1 printer\n"), secret);
        load(hosts);
        text_file from = file_of(2, "192.0.2.1 new\n#" + std::string(20'000, '#'));
        bool failed = false;
        fails_at = allocations + nth;
        try {
          if (now)
            hosts.take(std::move(from), secret);
          else
            hosts.begin(std::move(from), secret);
          while (hosts.has_newer() && hosts.step() == hosts_step::done) {
          }
        } catch (const std::bad_alloc&) {
          failed = true;
          hosts.give_up();
        }
        fails_at = 0;
        refused += failed ? 1 : 0;
        if (!failed)
          continue;
        CHECK(!hosts.loading());
        CHECK(hosts.was().number == 1);
        CHECK(has(hosts, "printer"));
        CHECK(!has(hosts, "new"));
      }
  CHECK(refused >= 6);
}

TEST_CASE("dns followed hosts: a short file is there after one step, and keeps no more memory "
          "than its text") {
  followed hosts;
  hosts.begin(file_of(1, "192.0.2.1 new\n"), secret);
  CHECK(hosts.step() == hosts_step::read);
  CHECK(!hosts.loading());
  CHECK(has(hosts, "new"));
  text_file from = file_of(2, std::string(100, '#'));
  std::string text;
  CHECK(dns::read_part(from, text, followed::max_file));
  CHECK_EQ(text.size(), 100u);
  CHECK(text.capacity() < 200u);
}

TEST_CASE("dns followed hosts: a file that fails, or is too long, leaves the old names") {
  followed hosts;
  hosts.take(file_of(1, "192.0.2.1 old\n"), secret);
  text_file bad = file_of(2, blocking_list(3000));
  bad.fails_after = 20'000;
  hosts.begin(bad, secret);
  CHECK(hosts.step() == hosts_step::done);
  CHECK(throws<io_failure>([&] { hosts.step(); }, dns::files_error::hosts_unreadable));
  hosts.give_up();
  CHECK(!hosts.loading());
  CHECK(has(hosts, "old"));
  CHECK(throws<io_failure>([&] { hosts.take(bad, secret); }, dns::files_error::hosts_unreadable));
  CHECK(has(hosts, "old"));
  CHECK(!hosts.loading());

  // To the last byte that may be read, and one more.
  text_file full = file_of(3, std::string(followed::max_file, '#'));
  full.part = 1 << 20;
  text_file over = file_of(4, full.text + '#');
  over.part = 1 << 20;
  CHECK(throws<out_of_space>([&] { hosts.take(over, secret); }, dns::files_error::too_large));
  CHECK(hosts.was().number == 1);
  hosts.take(full, secret);
  load(hosts);
  CHECK(hosts.was().number == 3);
}

TEST_CASE("dns followed hosts: a file taken now is in place of one that was loading") {
  followed hosts;
  hosts.begin(file_of(1, blocking_list(3000)), secret);
  hosts.step();
  hosts.take(file_of(2, "192.0.2.1 now\n"), secret);
  CHECK(!hosts.loading());
  CHECK(has(hosts, "now"));
  hosts.take(file_of(3, blocking_list(3000)), secret); // read, with its table still to be made
  CHECK(hosts.loading());
  CHECK(has(hosts, "now"));
  CHECK(hosts.step() == hosts_step::done);
  load(hosts);
  CHECK(has(hosts, "printer"));
}
