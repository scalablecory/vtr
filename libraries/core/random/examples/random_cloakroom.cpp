// A cloakroom that recognizes its own tickets, and keeps no list of them.
#include <cstdio>
#include <vtr/random/entropy.hpp>
#include <vtr/random/siphash.hpp>

using namespace vtr;

// guide: cloakroom
class cloakroom {
public:
  explicit cloakroom(random::key secret) : secret_(secret) {}

  // The code printed on the ticket for this hook. Nobody finds it without the secret.
  [[nodiscard]] std::uint64_t code_for(std::uint64_t hook) const {
    return random::siphash24_words(secret_, {hook});
  }
  [[nodiscard]] bool is_ours(std::uint64_t hook, std::uint64_t code) const {
    return code == code_for(hook);
  }

private:
  random::key secret_;
};

int main() {
  random::seeded_source chance(2026);
  random::key secret{0, 0};
  if (!random::make_key(chance, secret))
    return 1;
  const cloakroom tonight(random::derive(secret, 1)); // one secret, a key for each night
  const cloakroom tomorrow(random::derive(secret, 2));

  const std::uint64_t code = tonight.code_for(17);
  std::printf("hook 17: %016llx\n", static_cast<unsigned long long>(code));
  std::printf("hook 17 with it: %s\n", tonight.is_ours(17, code) ? "your coat" : "no");
  std::printf("hook 18 with it: %s\n", tonight.is_ours(18, code) ? "your coat" : "no");
  std::printf("hook 17 tomorrow: %s\n", tomorrow.is_ours(17, code) ? "your coat" : "no");
}
// guide: end
