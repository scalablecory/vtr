// Fuzzes the line that is kept for a user's password, as a damaged or a stranger's file may have
// it. It is taken or refused, and one that is taken says exactly what its cost, salt and result
// are: written again from them, digit by digit, it is the same line, so no two lines mean one
// thing. Only small costs are then worked through, whose answer must be no.
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/password.hpp>

namespace {

using namespace vtr::crypto;

constexpr weak_cost today{{.memory_kib = 8, .passes = 1}};

void require(bool right) {
  if (!right)
    __builtin_trap();
}

// How long a part of base64 is, and that nothing else is in it.
std::size_t digits(std::string_view part) {
  for (const char c : part)
    require((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '+' || c == '/');
  return part.size();
}

void taken(std::string_view line, const argon2_cost& cost) {
  const std::string front = "$argon2id$v=19$m=" + std::to_string(cost.memory_kib) +
                            ",t=" + std::to_string(cost.passes) +
                            ",p=" + std::to_string(cost.lanes) + "$";
  require(line.starts_with(front));
  line.remove_prefix(front.size());
  const std::size_t between = line.find('$');
  require(between != line.npos);
  const std::size_t salt = digits(line.substr(0, between)), hash = digits(line.substr(between + 1));
  require(salt >= 11 && salt <= 86 && salt % 4 != 1); // 8 to 64 bytes
  require(hash == 22 || hash == 32 || hash == 43 || hash == 54 || hash == 64 || hash == 75 ||
          hash == 86); // 16 to 64 bytes, by 8
  require(cost.valid() && cost.blocks() <= passphrase_box::most_allowed().blocks());
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size > 512)
    return 0;
  // Exactly as long as it is, so that a read behind it is seen.
  const std::vector<char> copy(data, data + size);
  const std::string_view line(copy.data(), copy.size());
  try {
    const password_checking work({.typed = "words", .kept = line}, today);
    const argon2_cost cost = work.start().cost();
    if (!line.empty())
      taken(line, cost);
    if (cost.work_kib() <= 64)
      require(!check_password({.typed = "words", .kept = line}, today));
  } catch (const vtr::malformed_data& e) {
    require(e.is(error::not_a_kept_password) || e.is(error::kept_too_costly));
  }
  return 0;
}
