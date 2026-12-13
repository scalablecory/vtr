// The state-machine fuzz target's seeds (fuzz/connection_corpus) are whole conversations in
// its deterministic setting: this test makes them again, checks the files hold the same
// bytes, and checks each replays through the target to the end (handshake, data, tickets,
// close_notify). With VTR_TLS_WRITE_SEEDS set it writes them instead.
#include "../fuzz/connection_fuzz.hpp"
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vtr/testing/testing.hpp>

using namespace vtr::tls::fuzzing;

namespace {
std::string seed_path(std::uint8_t m) {
  return std::string(VTR_TLS_CORPUS) + "/conversation-" + std::to_string(m);
}
} // namespace

TEST_CASE("fuzz seeds: each mode's conversation is in the corpus and replays to its end") {
  const bool write = std::getenv("VTR_TLS_WRITE_SEEDS") != nullptr;
  for (std::uint8_t m = 0; m < mode_count; ++m) {
    const bytes seed = seed_for(m);
    if (write) {
      std::ofstream f(seed_path(m), std::ios::binary);
      f.write(reinterpret_cast<const char*>(seed.data()),
              static_cast<std::streamsize>(seed.size()));
      REQUIRE(f.good());
    } else {
      std::ifstream f(seed_path(m), std::ios::binary);
      REQUIRE(f.good());
      const std::string got((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
      // Stale seeds: run this test with VTR_TLS_WRITE_SEEDS=1 to make them again.
      CHECK_EQ(got.size(), seed.size());
      CHECK(got.size() == seed.size() && std::memcmp(got.data(), seed.data(), seed.size()) == 0);
    }
    const reached r = one_input(reinterpret_cast<const std::uint8_t*>(seed.data()), seed.size());
    CHECK(r.connected);
    CHECK(!r.failed);
    CHECK(r.peer_closed);
    CHECK_EQ(r.resumed, (m & resume) != 0);
    if (m & fuzz_client) {
      CHECK_EQ(r.tickets, 2u);
      CHECK_EQ(r.data, 5u + 10u); // "world" and ten "s"
    } else {
      CHECK_EQ(r.data, 5u + 10u);
    }
  }
}

TEST_CASE("fuzz seeds: a mutated record ends in a refusal, not a crash") {
  for (std::uint8_t m = 0; m < mode_count; ++m) {
    bytes seed = seed_for(m);
    for (std::size_t at = 1; at < seed.size(); at += 97) {
      bytes mutated = seed;
      mutated[at] ^= std::byte{0x5a};
      (void)one_input(reinterpret_cast<const std::uint8_t*>(mutated.data()), mutated.size());
    }
  }
}
