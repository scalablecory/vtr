// question_stream against the slow model of fuzz/stream_model.hpp, over random scripts, and that
// the scripts bring about what they are there for.
#include <cstdint>
#include <vector>
#include <vtr/random/generator.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/testing/testing.hpp>

#include "../fuzz/stream_model.hpp"

using namespace vtr;

TEST_CASE("dns stream model: random questions, answers and pieces come out as in the model") {
  stream_model::tally all;
  for (std::uint64_t seed = 1; seed <= 20'000; ++seed) {
    random::generator dice(random::key{seed, 17});
    std::vector<std::byte> script(20 + dice.below(400));
    for (std::byte& each : script)
      each = static_cast<std::byte>(dice.next32());
    // In most scripts no bytes come from nowhere: a stream lives longer without them.
    if (seed % 8 != 0)
      for (std::byte& each : script)
        if (const auto value = std::to_integer<unsigned>(each) % 8; value == 5 || value == 6)
          each |= std::byte{7};
    const auto seen = stream_model::run(script);
    if (seen.differs)
      CHECK_EQ(seed, 0u); // prints it
    all.asked += seen.asked;
    all.given_up += seen.given_up;
    all.answered += seen.answered;
    all.late += seen.late;
    all.cut += seen.cut;
    all.broken += seen.broken;
    all.not_followed += seen.not_followed;
  }
  CHECK(all.asked > 50'000);
  CHECK(all.given_up > 5'000);
  CHECK(all.answered > 20'000);
  CHECK(all.late > 5'000);
  CHECK(all.cut > 1'000);
  CHECK(all.broken > 1'000);
  CHECK(all.not_followed > 500);
  std::printf("asked %u, given up %u, answered %u, late %u, cut %u, broken %u, not followed %u\n",
              all.asked, all.given_up, all.answered, all.late, all.cut, all.broken,
              all.not_followed);
}
