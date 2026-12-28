// BLAKE2b (RFC 7693) and Argon2id (RFC 9106) against their RFCs' vectors, against Python's
// BLAKE2b, and against the reference implementation's answers and a second, slow implementation
// (tests/vectors/argon2id.rsp).
#include "vectors.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/argon2.hpp>
#include <vtr/crypto/blake2b.hpp>
#include <vtr/crypto/hex.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/testing/own_stack.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::crypto::testing;
using crypto::argon2_block;
using crypto::argon2_cost;

namespace {

// RFC 7693, appendix E: a Fibonacci generator.
std::vector<std::byte> sequence(std::size_t size) {
  std::uint32_t a = 0xDEAD4BADu * static_cast<std::uint32_t>(size), b = 1;
  std::vector<std::byte> out(size);
  for (std::byte& one : out) {
    const std::uint32_t t = a + b;
    a = b;
    b = t;
    one = static_cast<std::byte>(t >> 24);
  }
  return out;
}

template <std::size_t N>
void self_test_row(crypto::blake2b<32>& all) {
  const auto key = sequence(N);
  for (const std::size_t size : {0, 3, 128, 129, 255, 1024}) {
    const auto in = sequence(size);
    all.update(crypto::blake2b<N>::hash(in));
    crypto::blake2b<N> keyed(key);
    keyed.update(in);
    all.update(keyed.finish());
  }
}

// Every length of a message up to 300 under a result and a key of N bytes, in one hash.
template <std::size_t N>
void every_length(crypto::sha256& all) {
  std::vector<std::byte> in(300);
  for (std::size_t i = 0; i < in.size(); ++i)
    in[i] = static_cast<std::byte>(i * 7 + N);
  for (std::size_t size = 0; size <= in.size(); ++size) {
    const auto message = std::span(in).first(size);
    all.update(crypto::blake2b<N>::hash(message));
    crypto::blake2b<N> keyed{std::span(in).first(N)};
    keyed.update(message);
    all.update(keyed.finish());
  }
}

template <class Kind, class Call>
bool refuses(vtr::errc code, Call call) {
  try {
    call();
  } catch (const Kind& e) {
    return e.is(code);
  }
  return false;
}

void (*volatile slow)(std::span<std::byte>, crypto::input, crypto::input, const argon2_cost&,
                      std::span<argon2_block>, crypto::input, crypto::input) = crypto::argon2id;

} // namespace

TEST_CASE("crypto-argon2: blake2b gives RFC 7693's digest of abc") {
  CHECK_EQ(to_hex(crypto::blake2b<>::hash("abc")),
           std::string("ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d1"
                       "7d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386edd4009923"));
}

TEST_CASE("crypto-argon2: blake2b passes RFC 7693's self-test, with keys and without") {
  crypto::blake2b<32> all;
  self_test_row<20>(all);
  self_test_row<32>(all);
  self_test_row<48>(all);
  self_test_row<64>(all);
  CHECK_EQ(to_hex(all.finish()),
           std::string("c23a7800d98123bd10f506c61e29da5603d763b8bbad2e737f5e765a7bccd475"));
}

TEST_CASE("crypto-argon2: blake2b agrees with Python's at every length") {
  // hashlib.blake2b, the same loop: sha256 over all digests.
  crypto::sha256 all;
  every_length<1>(all);
  every_length<31>(all);
  every_length<64>(all);
  CHECK_EQ(to_hex(all.finish()),
           std::string("57dae8b6621f68d2d5167a553b15de4488c22d19089c5dc6c491eafb54bbac09"));
}

TEST_CASE("crypto-argon2: blake2b takes a message in any pieces") {
  const auto in = sequence(3 * 128 + 17);
  const auto whole = crypto::blake2b<64>::hash(in);
  for (std::size_t cut = 0; cut <= in.size(); ++cut) {
    crypto::blake2b<64> h;
    h.update(std::span(in).first(cut));
    const auto half = h.finish(); // looks, and changes nothing
    CHECK(half == crypto::blake2b<64>::hash(std::span(in).first(cut)));
    h.update(std::span(in).subspan(cut));
    CHECK(h.finish() == whole);
  }
}

TEST_CASE("crypto-argon2: blake2b refuses a key that is none") {
  static crypto::blake2b<32> (*volatile keyed)(std::span<const std::byte>) =
      [](std::span<const std::byte> key) { return crypto::blake2b<32>(key); };
  const std::array<std::byte, 65> key{};
  (void)keyed(std::span(key).first(64));
  (void)keyed(std::span(key).first(1));
  CHECK(refuses<vtr::invalid_argument>(errc::invalid_argument, [] { (void)keyed({}); }));
  CHECK(refuses<vtr::invalid_argument>(errc::invalid_argument, [&] { (void)keyed(key); }));
  // The state under it has no refusal: too long a key is its caller's broken promise.
  static void (*volatile state)(std::size_t) = [](std::size_t size) {
    const std::array<std::byte, 65> zeros{};
    crypto::detail::blake2b_state one(32, std::span(zeros).first(size));
    std::array<std::byte, 32> out{};
    one.finish(out);
  };
  state(64);
  const auto [ended, why] = testing::panics_with([] { state(65); });
  CHECK(ended);
  CHECK(why.contains("key.size() <= max_size"));
}

TEST_CASE("crypto-argon2: argon2id gives the RFC's, the reference's and the model's answers") {
  const auto cases = read_vectors("argon2id.rsp");
  REQUIRE(cases.size() == 15);
  for (const auto& c : cases) {
    const argon2_cost cost{.memory_kib = static_cast<std::uint32_t>(std::stoul(c["memory"])),
                           .passes = static_cast<std::uint32_t>(std::stoul(c["passes"])),
                           .lanes = static_cast<std::uint32_t>(std::stoul(c["lanes"]))};
    std::vector<argon2_block> memory(cost.blocks());
    for (argon2_block& block : memory) // whatever was there before does not matter
      std::ranges::fill(block.words, 0xa5a5a5a5a5a5a5a5u);
    std::vector<std::byte> tag(c["tag"].size() / 2);
    crypto::argon2id(tag, hex(c["password"]), hex(c["salt"]), cost, memory, hex(c["secret"]),
                     hex(c["extra"]));
    CHECK_EQ(to_hex(tag), c["tag"]);
  }
}

TEST_CASE("crypto-argon2: argon2id leaves nothing in the memory, and takes no more than it says") {
  constexpr argon2_cost cost{.memory_kib = 35, .passes = 2, .lanes = 2};
  static_assert(cost.blocks() == 32 + argon2_cost::work_blocks);
  static_assert(cost.bytes() == 36 * 1024);
  std::vector<argon2_block> memory(cost.blocks() + 1);
  std::ranges::fill(memory.back().words, 7u);
  std::array<std::byte, 32> key;
  crypto::argon2id(key, "words", "saltsalt", cost, memory);
  for (std::size_t i = 0; i + 1 < memory.size(); ++i)
    CHECK(std::ranges::all_of(memory[i].words, [](std::uint64_t w) { return w == 0; }));
  CHECK(std::ranges::all_of(memory.back().words, [](std::uint64_t w) { return w == 7; }));
}

TEST_CASE("crypto-argon2: a run in steps of any size gives the same answer") {
  // Segments of 160 blocks, longer than what one block of addresses serves, in two lanes.
  constexpr argon2_cost cost{.memory_kib = 1280, .passes = 2, .lanes = 2};
  std::vector<argon2_block> memory(cost.blocks());
  std::array<std::byte, 32> whole;
  crypto::argon2id(whole, "words", "saltsalt", cost, memory, "pepper", "more");
  const crypto::argon2id_start start(32, "words", "saltsalt", cost, "pepper", "more");
  for (const std::uint32_t step : {1u, 7u, 128u, 159u, 160u, 161u, 2000u}) {
    std::array<std::byte, 32> key;
    crypto::argon2id_run run(start, memory);
    std::uint32_t steps = 1;
    while (!run.fill(step))
      ++steps;
    // All blocks but the first two of each lane, in the first pass.
    constexpr std::uint32_t made = 2 * 1280 - 4;
    CHECK(steps >= made / step && steps <= made / step + 1);
    run.result(key);
    CHECK(key == whole);
  }
  crypto::argon2id_run none(start, memory);
  std::uint32_t steps = 0;
  while (!none.fill(0) && steps < 5000) // one at least, or it would never end
    ++steps;
  CHECK(steps < 5000);
}

TEST_CASE("crypto-argon2: a run wipes its memory in steps, and at its end what they left") {
  constexpr argon2_cost cost{.memory_kib = 32, .passes = 1};
  std::vector<argon2_block> memory(cost.blocks());
  const auto zeros = [&] {
    return std::ranges::count_if(memory, [](const argon2_block& block) {
      return std::ranges::all_of(block.words, [](std::uint64_t w) { return w == 0; });
    });
  };
  const auto all = static_cast<std::ptrdiff_t>(memory.size());
  {
    const crypto::argon2id_start start(32, "words", "saltsalt", cost);
    crypto::argon2id_run run(start, memory);
    while (!run.fill(100)) {
    }
    CHECK_EQ(zeros(), 0);
    CHECK(!run.wipe(10));
    CHECK_EQ(zeros(), 10);
    CHECK(!run.wipe(25));
    CHECK(run.wipe(1));
    CHECK_EQ(zeros(), all);
    CHECK(run.wipe(1));
  }
  {
    const crypto::argon2id_start start(32, "words", "saltsalt", cost);
    crypto::argon2id_run run(start, memory); // and ends in the middle
    (void)run.fill(5);
    CHECK(zeros() < all);
  }
  CHECK_EQ(zeros(), all);
}

TEST_CASE("crypto-argon2: what a run starts from does not stay when it goes") {
  constexpr argon2_cost cost{.memory_kib = 32, .passes = 1};
  alignas(crypto::argon2id_start) std::array<std::byte, sizeof(crypto::argon2id_start)> room;
  auto* const start = new (room.data()) crypto::argon2id_start(32, "words", "saltsalt", cost);
  const auto kept = room;
  start->~argon2id_start();
  std::size_t same = 0;
  for (std::size_t i = 0; i < room.size(); ++i)
    same += room[i] == kept[i] && kept[i] != std::byte{};
  CHECK(same <= sizeof(argon2_cost) + 4); // the cost and the size, which are no secrets
}

TEST_CASE("crypto-argon2: argon2id refuses what RFC 9106 has no answer for") {
  const std::array<std::byte, 32> untouched{};
  std::array<std::byte, 32> key{};
  std::vector<argon2_block> memory(64);
  const auto refused = [&](std::size_t size, std::string_view salt, argon2_cost cost) {
    const bool threw = refuses<vtr::invalid_argument>(errc::invalid_argument, [&] {
      slow(std::span(key).first(size), "words", salt, cost, memory, {}, {});
    });
    return threw && key == untouched;
  };
  CHECK(refused(3, "saltsalt", {8, 1, 1}));
  CHECK(refused(32, "saltsal", {8, 1, 1}));
  CHECK(refused(32, "saltsalt", {7, 1, 1}));
  CHECK(refused(32, "saltsalt", {15, 1, 2}));
  CHECK(refused(32, "saltsalt", {8, 0, 1}));
  CHECK(refused(32, "saltsalt", {8, 1, 0}));
  constexpr std::uint32_t most = std::numeric_limits<std::uint32_t>::max();
  CHECK(refused(32, "saltsalt", {most, 1, 1u << 24}));
  CHECK((argon2_cost{most, 1, (1u << 24) - 1}.valid()));
  CHECK_EQ((argon2_cost{most, most, 1}.work_kib()), std::uint64_t(most) * most + 32);
  CHECK_EQ((argon2_cost{8u << 24, 1, (1u << 24) - 1}.work_kib()),
           (std::uint64_t(8) << 24) + 32 * ((std::uint64_t(1) << 24) - 1));
  CHECK_EQ((argon2_cost{8, 1, 0}.blocks()), 0u);
  CHECK_EQ((argon2_cost{most, 1, 1}.bytes()), ((std::uint64_t(1) << 32) - 4 + 4) * 1024);

  // One block too few, and just enough.
  constexpr argon2_cost cost{16, 1, 2};
  const auto few = std::span(memory).first(cost.blocks() - 1);
  CHECK(refuses<vtr::out_of_space>(errc::no_space,
                                   [&] { slow(key, "words", "saltsalt", cost, few, {}, {}); }));
  CHECK(key == untouched);
  slow(key, "words", "saltsalt", cost, std::span(memory).first(cost.blocks()), {}, {});
  CHECK(key != untouched);
}

TEST_CASE("crypto-argon2: every part of the question changes the key") {
  constexpr argon2_cost cost{16, 1, 1};
  std::vector<argon2_block> memory(64);
  const auto key = [&](crypto::input words, crypto::input salt, argon2_cost c,
                       crypto::input pepper = {}, crypto::input associated = {}) {
    std::array<std::byte, 32> out;
    crypto::argon2id(out, words, salt, c, memory, pepper, associated);
    return out;
  };
  const std::vector<std::array<std::byte, 32>> all = {
      key("words", "saltsalt", cost),
      key("word", "ssaltsalt", cost),
      key("words", "saltsalu", cost),
      key("words", "saltsalt", {17, 1, 1}), // the same blocks, and still another key
      key("words", "saltsalt", {16, 2, 1}),
      key("words", "saltsalt", {16, 1, 2}),
      key("words", "saltsalt", cost, "p"),
      key("words", "saltsalt", cost, {}, "p"),
      key("", "saltsalt", cost)};
  for (std::size_t i = 0; i < all.size(); ++i)
    for (std::size_t j = 0; j < i; ++j)
      CHECK(all[i] != all[j]);
}

TEST_CASE("crypto-argon2: the named costs are valid, and each asks for more than the one before") {
  constexpr argon2_cost named[] = {argon2_cost::small_machine(), argon2_cost::half_a_second(),
                                   argon2_cost::few_seconds()};
  for (const argon2_cost& cost : named)
    CHECK(cost.valid());
  CHECK(named[0].bytes() < named[1].bytes() && named[1].bytes() < named[2].bytes());
  CHECK(named[0].work_kib() < named[1].work_kib() && named[1].work_kib() < named[2].work_kib());
}

#if defined(VTR_TESTING_OWN_STACK)
TEST_CASE("crypto-argon2: blake2b leaves neither its message nor its work on the stack") {
  constexpr std::string_view text = "my passphrase is a horse that is correct, and a battery that "
                                    "somebody has stapled to it one day";
  const std::vector<std::byte> message(crypto::bytes_of(text).begin(),
                                       crypto::bytes_of(text).end());
  // The compression's 16 words after its rounds, and the half of the result that is not given
  // out, by a second implementation in Python whose other half is hashlib's result.
  const auto rounds =
      crypto::from_hex<128>("14f1cca844c83edd22cd91614549bdf8146ca0d5df5ed66ac1f71e1e599a5ac0"
                            "c364747aa2a92db20cdef76e2cd61bed5f5e649fe1f351dd427fb9a591016d35"
                            "6c87d79a861f38de754fdb86738dddd7e30000cc5082921e2eef7f2149c4d9fb"
                            "50112272adc4187cfbb0aa0e7fec698588adf68546edc21bcbd02e6a9784d1fd");
  const auto rest =
      crypto::from_hex<32>("42f7b0a5703f3b9fe802634bdf5277f3bc4ed3e10cc710d9f08ee9dc1f485c93");
  REQUIRE(rounds && rest);
  crypto::blake2b<32>::digest out{};
  testing::own_stack stack;
  auto work = [&] { out = crypto::blake2b<32>::hash(message); };
  stack.run(work);
  CHECK(crypto::hex(out).view() ==
        "50bfa6c0a5310f696c258063b36a0794dc9434e7fd2f2a481e2e7c602aabcc9e");
  for (std::size_t at = 0; at + 32 <= message.size(); at += 32)
    CHECK(!stack.holds(std::span(message).subspan(at, 32)));
  for (std::size_t at = 0; at < rounds->size(); at += 16)
    CHECK(!stack.holds(std::span(*rounds).subspan(at, 16)));
  CHECK(!stack.holds(std::span(*rest).first(16)));
  CHECK(!stack.holds(std::span(*rest).last(16)));
}

TEST_CASE("crypto-argon2: neither H_0 nor the key stays on the stack") {
  const std::vector<std::byte> words(crypto::bytes_of("correct horse").begin(),
                                     crypto::bytes_of("correct horse").end());
  std::array<std::byte, 16> salt;
  for (std::size_t i = 0; i < salt.size(); ++i)
    salt[i] = static_cast<std::byte>(i + 1);
  constexpr argon2_cost cost{67, 2, 2};
  // By tools/crypto-vectors/argon2_model.py's parts, for a key of 64 bytes.
  const auto h0 =
      crypto::from_hex<64>("972108edb28e6b6d8f3dad12e9d9a12f85c778581f4e9876daaddaac45b7d0a9"
                           "fb84cd419eac1f961a858788efeca1a7a4b0c5c065da69146d8909985c9d7aac");
  REQUIRE(h0.has_value());
  std::vector<argon2_block> memory(cost.blocks());
  // 64 bytes come from one hash, and 128 through the links of H'.
  for (const std::size_t size : {std::size_t{64}, std::size_t{128}}) {
    std::vector<std::byte> key(size);
    testing::own_stack stack;
    auto work = [&] { crypto::argon2id(key, words, salt, cost, memory); };
    stack.run(work);
    if (size == 64) {
      CHECK(crypto::hex(std::span<const std::byte>(key).first<8>()).view() == "2ce117e70243e6dc");
      CHECK(!stack.holds(std::span(*h0).first(32)));
      CHECK(!stack.holds(std::span(*h0).last(32)));
    }
    for (std::size_t at = 0; at < size; at += 16)
      CHECK(!stack.holds(std::span(key).subspan(at, 16)));
    CHECK(!stack.holds(words));
  }
}
#endif
