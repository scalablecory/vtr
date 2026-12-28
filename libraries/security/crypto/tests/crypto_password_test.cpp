// crypto::keep_password and check_password: the lines against those of Argon2's reference
// implementation, what is no such line, that every "no" is paid for alike, and that a cost that
// has risen is told.
#include "sources.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/password.hpp>
#include <vtr/testing/own_stack.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using crypto::argon2_block;
using crypto::argon2_cost;
using crypto::check_password;
using crypto::keep_password;
using crypto::password_checking;
using crypto::password_making;
using crypto::weak_cost;

namespace {

constexpr argon2_cost cost{.memory_kib = 64, .passes = 2};
constexpr weak_cost weak{cost};

std::string kept_for(std::string_view typed, const argon2_cost& at = cost) {
  auto chance = counting_source();
  return std::string(keep_password(typed, weak_cost{at}, chance).view());
}

// What check_password says: 'y'es, 'o'ld and yes, 'n'o; or what it throws: '#' for what is no kept
// line, '$' for one that costs too much, '?' anything else.
char says(std::string_view typed, std::string_view kept, const argon2_cost& today = cost) {
  try {
    const auto answer = check_password({.typed = typed, .kept = kept}, weak_cost{today});
    return !answer ? 'n' : answer.outdated() ? 'o' : 'y';
  } catch (const malformed_data& e) {
    return !e.is(errc::malformed)                     ? '?'
           : e.is(crypto::error::not_a_kept_password) ? '#'
           : e.is(crypto::error::kept_too_costly)     ? '$'
                                                      : '?';
  }
}

// How many KiB a check goes through, and how many blocks it asks for at most.
struct price {
  std::uint64_t kib = 0, blocks = 0;
  bool right = false;
};
price price_of(std::string_view typed, std::string_view kept, const argon2_cost& today) {
  password_checking work({.typed = typed, .kept = kept}, weak_cost{today});
  price out{.blocks = work.blocks()};
  std::vector<argon2_block> memory(static_cast<std::size_t>(work.blocks()));
  for (bool more = true; more;) {
    out.kib += work.start().cost().work_kib();
    crypto::argon2id_run run(work.start(), memory);
    while (!run.fill(1000)) {
    }
    more = work.take(run);
  }
  out.right = bool(work.result());
  return out;
}

} // namespace

TEST_CASE("password: the line has the cost and the salt, and opens for the same password only") {
  auto chance = counting_source();
  const auto line = keep_password("correct horse", weak, chance);
  CHECK_EQ(chance.delivered, 16u);
  // The salt is the bytes 1 to 16.
  CHECK(line.view().starts_with("$argon2id$v=19$m=64,t=2,p=1$AQIDBAUGBwgJCgsMDQ4PEA$"));
  CHECK_EQ(line.view().size(),
           std::string_view("$argon2id$v=19$m=64,t=2,p=1$").size() + 22 + 1 + 43);
  std::string column;
  column = line; // as a program keeps it
  CHECK_EQ(says("correct horse", column), 'y');
  for (const std::string_view wrong : {"correct hors", "correct horse ", "Correct horse", "", "x"})
    CHECK_EQ(says(wrong, column), 'n');
  CHECK(keep_password("correct horse", weak, chance).view() != line.view()); // another salt
}

TEST_CASE("password: lines of Argon2's reference implementation are checked as they are") {
  // From its src/test.c, which writes them with a salt of 8 bytes.
  constexpr argon2_cost today{.memory_kib = 256, .passes = 2};
  constexpr std::string_view one = "$argon2id$v=19$m=256,t=2,p=1$c29tZXNhbHQ$"
                                   "nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4";
  constexpr std::string_view two_lanes = "$argon2id$v=19$m=256,t=2,p=2$c29tZXNhbHQ$"
                                         "bQk8UB/VmZZF4Oo79iDXuL5/0ttZwg2f/5U52iv1cDc";
  CHECK_EQ(says("password", one, today), 'y');
  CHECK_EQ(says("password", two_lanes, today), 'y');
  CHECK_EQ(says("Password", one, today), 'n');
  CHECK_EQ(says("password",
                "$argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHQ$"
                "CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc",
                {.memory_kib = 65536, .passes = 2}),
           'y');
}

TEST_CASE("password: a line of any size of salt and result, and the longest one") {
  // Made here with argon2id, whose answers have tests of their own.
  constexpr std::string_view digits =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  const auto base64 = [&](std::span<const std::byte> bytes) {
    std::string bits, out;
    for (const std::byte one : bytes)
      for (int i = 7; i >= 0; --i)
        bits += (std::to_integer<int>(one) >> i) & 1 ? '1' : '0';
    bits.append((6 - bits.size() % 6) % 6, '0');
    for (std::size_t i = 0; i < bits.size(); i += 6)
      out += digits[std::strtoul(bits.substr(i, 6).c_str(), nullptr, 2)];
    return out;
  };
  std::vector<argon2_block> memory(cost.blocks());
  const auto line = [&](std::size_t salt_size, std::size_t hash_size) {
    std::vector<std::byte> salt(salt_size), hash(hash_size);
    for (std::size_t i = 0; i < salt.size(); ++i)
      salt[i] = static_cast<std::byte>(0xf0 + i * 7);
    crypto::argon2id(hash, "words", salt.size() < 8 ? std::vector<std::byte>(8) : salt, cost,
                     memory);
    return "$argon2id$v=19$m=64,t=2,p=1$" + base64(salt) + "$" + base64(hash);
  };
  for (std::size_t size = 7; size <= 65; ++size) {
    CHECK_EQ(says("words", line(size, 32)), size < 8 || size > 64 ? '#' : 'y');
    if (size >= 15)
      CHECK_EQ(says("words", line(16, size)), size < 16 || size > 64 || size % 8 != 0 ? '#' : 'y');
  }
  // No cost needs more room than a line has, whatever its numbers.
  CHECK_EQ(std::string_view("$argon2id$v=19$m=4294967295,t=4294967295,p=16777215$").size() + 22 +
               1 + 43,
           crypto::kept_password::most_size);
}

TEST_CASE("password: what is no such line is refused, and never compared") {
  const std::string good = kept_for("words");
  CHECK_EQ(says("words", good), 'y');
  // As a program meets them: the password itself, others' forms, and a column that cut the line.
  for (const std::string_view other :
       {"words", "$2b$12$R9h/cIPz0gi.URNNX3kh2OPST9/PgBkqquzi.Ss7KIUgO2t0jWMUW", " ", "$", "null",
        "$argon2i$v=19$m=64,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4"}) {
    CHECK_EQ(says(other, other), '#');
    CHECK_EQ(says("words", other), '#');
  }
  for (std::size_t size = 1; size < good.size(); ++size) {
    // Cut after 24 of the 32 bytes it could be another program's line, with a shorter result. After
    // 16 it could be too, but for the bits that are over there.
    const char said = says("words", std::string_view(good).substr(0, size));
    CHECK_EQ(said, size == good.size() - 43 + 32 ? 'n' : '#');
  }
  const auto with = [&](std::string_view from, std::string_view to) {
    std::string out = good;
    const auto at = out.find(from);
    REQUIRE(at != out.npos);
    return out.replace(at, from.size(), to);
  };
  for (const std::string& changed : {good + " ",
                                     good + "\n",
                                     good + "$",
                                     " " + good,
                                     with("m=64", "m=064"),
                                     with("m=64", "m="),
                                     with("m=64", "m=+64"),
                                     with("m=64", "m=4294967296"),
                                     with("m=64", "m=18446744073709551680"),
                                     with("m=64", "m=7"),
                                     with("t=2", "t=0"),
                                     with("p=1", "p=0"),
                                     with("v=19", "v=16"),
                                     with("t=2,p=1", "p=1,t=2"),
                                     with(",p=1", ",p=1,data=aa"),
                                     with("AQID", "AQI!"),
                                     with("AQID", "AQI="),
                                     with("DQ4PEA", "DQ4PEB"),
                                     with("argon2id", "Argon2id"),
                                     std::string(good).append(1, '\0')})
    CHECK_EQ(says("words", changed), '#');
}

TEST_CASE("password: a line that asks for too much is refused before its memory is taken") {
  const auto asks = [](std::string_view m, std::string_view t, std::string_view p) {
    return "$argon2id$v=19$m=" + std::string(m) + ",t=" + std::string(t) + ",p=" + std::string(p) +
           "$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4";
  };
  CHECK_EQ(says("words", asks("4294967295", "1", "1")), '$');
  CHECK_EQ(says("words", asks("1048580", "1", "1")), '$'); // 1 GiB, and a little
  CHECK_EQ(says("words", asks("64", "4294967295", "1")), '$');
  CHECK_EQ(says("words", asks("65536", "1", "65")), '$');
  // Just within: only looked at, as each takes seconds.
  for (const std::string& line : {asks("1048576", "4", "1"), asks("65536", "1", "64")}) {
    const password_checking work({.typed = "words", .kept = line}, weak);
    CHECK(work.blocks() >= 65536);
  }
}

TEST_CASE("password: a name that nobody has costs what a wrong password costs") {
  const std::string line = kept_for("words");
  const price nobody = price_of("words", "", cost), wrong = price_of("word", line, cost),
              right = price_of("words", line, cost);
  CHECK(!nobody.right && !wrong.right && right.right);
  CHECK_EQ(nobody.kib, cost.work_kib());
  CHECK_EQ(wrong.kib, nobody.kib);
  CHECK_EQ(right.kib, nobody.kib);
  CHECK_EQ(nobody.blocks, cost.blocks());
  // And what is typed for nobody is never right: not nothing, nor what an empty line may come to.
  CHECK_EQ(says("", ""), 'n');
  CHECK_EQ(says("", {}), 'n');
}

TEST_CASE("password: a wrong one for an older line is paid up to today's cost") {
  // Less memory, fewer passes, a little less, and both; and a work that is no multiple of today's.
  constexpr argon2_cost today{.memory_kib = 200, .passes = 3};
  for (const argon2_cost older :
       {argon2_cost{8, 1}, argon2_cost{200, 1}, argon2_cost{200, 2}, argon2_cost{190, 3},
        argon2_cost{64, 7}, argon2_cost{198, 3}, argon2_cost{599, 1}, argon2_cost{300, 1}}) {
    const std::string line = kept_for("words", older);
    const price wrong = price_of("word", line, today);
    CHECK(!wrong.right);
    // What it lacks at most: a run of fewer than 8 KiB, which there is none of, and what does not
    // divide by the passes. The lane that begins twice is 32 KiB more.
    CHECK(wrong.kib + 8 >= today.work_kib());
    CHECK(wrong.kib <= today.work_kib() + 32);
    CHECK(wrong.blocks >= older.blocks());
    // The rightful user does not wait for it.
    const price right = price_of("words", line, today);
    CHECK(right.right);
    CHECK_EQ(right.kib, older.work_kib());
  }
}

TEST_CASE("password: a right one says whether it was kept at a lower cost than today's") {
  const std::string line = kept_for("words");
  CHECK_EQ(says("words", line, cost), 'y');
  CHECK_EQ(says("words", line, {64, 3}), 'o');
  CHECK_EQ(says("words", line, {72, 2}), 'o');
  CHECK_EQ(says("words", line, {72, 1}), 'o'); // more memory, and less work
  CHECK_EQ(says("words", line, {32, 5}), 'o'); // the other way round
  CHECK_EQ(says("words", line, {64, 1}), 'y');
  CHECK_EQ(says("words", line, {32, 2}), 'y');
  // Nobody is told so of a wrong one.
  const auto wrong = check_password({.typed = "word", .kept = line}, weak_cost{{72, 3}});
  CHECK(!wrong);
  CHECK(!wrong.outdated());
  // Kept anew at today's it is not old any more.
  CHECK_EQ(says("words", kept_for("words", {72, 1}), {72, 1}), 'y');
}

TEST_CASE("password: no password, too low a cost and no chance make no line") {
  auto chance = counting_source();
  const auto thrown = [&](auto call) -> char {
    try {
      call();
    } catch (const invalid_argument& e) {
      return e.is(crypto::error::empty_passphrase) ? 'p'
             : e.is(crypto::error::cost_too_low)   ? 'c'
             : e.is(crypto::error::cost_too_high)  ? 'h'
             : e.is(errc::invalid_argument)        ? 'i'
                                                   : '?';
    } catch (const io_failure& e) {
      return e.is(crypto::error::entropy_failure) ? 'e' : '?';
    } catch (const out_of_space& e) {
      return e.is(errc::no_space) ? 's' : '?';
    }
    return '-';
  };
  CHECK_EQ(thrown([&] { (void)keep_password("", weak, chance); }), 'p');
  CHECK_EQ(thrown([&] { (void)keep_password("words", argon2_cost{64, 3}, chance); }), 'c');
  CHECK_EQ(thrown([&] { (void)keep_password("words", weak_cost{{4, 3}}, chance); }), 'i');
  CHECK_EQ(
      thrown([&] { (void)check_password({.typed = "words", .kept = ""}, argon2_cost{64, 3}); }),
      'c');
  // One whose lines the same program would refuse: too many lanes, too much memory, too much work.
  const argon2_cost over[] = {{8 * 1024, 5, 128}, {1024 * 1024 + 4, 1}, {8, 530'000}};
  for (const argon2_cost& high : over) {
    CHECK_EQ(thrown([&] { (void)keep_password("words", weak_cost{high}, chance); }), 'h');
    CHECK_EQ(thrown([&] { (void)check_password({.typed = "words", .kept = ""}, weak_cost{high}); }),
             'h');
  }
  CHECK_EQ(thrown([&] { (void)keep_password("words", over[0], chance); }), 'h'); // it is enough()
  scripted_source none = counting_source();
  none.good = 0;
  CHECK_EQ(thrown([&] { (void)keep_password("words", weak, none); }), 'e');
  // In the caller's memory: one block too few, and enough.
  std::vector<argon2_block> memory(cost.blocks());
  const auto few = std::span(memory).first(memory.size() - 1);
  const std::string line = kept_for("words");
  CHECK_EQ(thrown([&] { (void)keep_password("words", weak, chance, few); }), 's');
  CHECK_EQ(thrown([&] { (void)check_password({.typed = "words", .kept = line}, weak, few); }), 's');
  CHECK(check_password({.typed = "words", .kept = line}, weak, memory));
  auto again = counting_source();
  CHECK_EQ(std::string(keep_password("words", weak, again, memory).view()), line);
  // An older line needs the memory of today's cost, too: before the work, not in the middle.
  std::vector<argon2_block> small(argon2_cost{8, 1}.blocks());
  const std::string old = kept_for("words", {8, 1});
  CHECK_EQ(thrown([&] { (void)check_password({.typed = "words", .kept = old}, weak, small); }),
           's');
}

#if defined(VTR_TESTING_OWN_STACK)
TEST_CASE("password: neither what was typed nor what it comes to stays on the stack") {
  constexpr std::string_view typed = "correct horse battery staple";
  std::vector<argon2_block> memory(cost.blocks());
  const std::string line = kept_for(typed);
  std::array<std::byte, 32> hash;
  std::array<std::byte, 16> salt;
  for (std::size_t i = 0; i < salt.size(); ++i)
    salt[i] = static_cast<std::byte>(i + 1);
  crypto::argon2id(hash, typed, salt, cost, memory);
  bool right = false;
  testing::own_stack stack;
  // The line is known to who has the file: the hash is looked for after a check of another one.
  auto work = [&] { right = bool(check_password({.typed = typed, .kept = line}, weak, memory)); };
  stack.run(work);
  CHECK(right);
  for (std::size_t at = 0; at + 16 <= typed.size(); ++at)
    CHECK(!stack.holds(std::as_bytes(std::span(typed)).subspan(at, 16)));
}
#endif
