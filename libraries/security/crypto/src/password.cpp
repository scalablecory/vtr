// The line that is kept for a user's password: written, read and compared. Its form is the PHC
// string format (github.com/P-H-C/phc-string-format) as Argon2's reference implementation has it.
#include <algorithm>
#include <limits>
#include <optional>
#include <vtr/core/panic.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/detail/declassify.hpp>
#include <vtr/crypto/password.hpp>
#include <vtr/crypto/secret.hpp>

namespace vtr::crypto {

namespace {

constexpr std::size_t new_hash_size = 32;
constexpr std::string_view beginning = "$argon2id$v=19$m=";
constexpr std::string_view base64_digits =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
constexpr std::size_t base64_size(std::size_t bytes) { return (bytes * 8 + 5) / 6; }

constexpr std::size_t most_digits = 10; // of a number of 32 bits
static_assert(kept_password::most_size == beginning.size() + most_digits +
                                              std::string_view(",t=").size() + most_digits +
                                              std::string_view(",p=").size() + 8 + 1 +
                                              base64_size(16) + 1 + base64_size(new_hash_size));

// A line that is read from its front, one part after the other; each call says whether the part
// was there.
class reader {
public:
  explicit reader(std::string_view text) noexcept : left_(text) {}
  bool word(std::string_view expected) noexcept {
    if (!left_.starts_with(expected))
      return false;
    left_.remove_prefix(expected.size());
    return true;
  }
  // A number as the format writes it: digits alone, and no zero in front.
  bool number(std::uint32_t& out) noexcept {
    std::uint64_t value = 0;
    std::size_t digits = 0;
    while (digits < left_.size() && left_[digits] >= '0' && left_[digits] <= '9') {
      value = value * 10 + static_cast<unsigned>(left_[digits] - '0');
      if (value > std::numeric_limits<std::uint32_t>::max())
        return false;
      ++digits;
    }
    if (digits == 0 || (digits > 1 && left_[0] == '0'))
      return false;
    left_.remove_prefix(digits);
    out = static_cast<std::uint32_t>(value);
    return true;
  }
  // Base64 without padding up to `$` or the end: at least `least` bytes, and no more than fit.
  bool base64(std::span<std::byte> out, std::size_t least, std::size_t& size) noexcept {
    const std::string_view text = left_.substr(0, left_.find('$'));
    left_.remove_prefix(text.size());
    size = text.size() * 6 / 8;
    if (size < least || size > out.size() || text.size() != base64_size(size))
      return false;
    std::uint32_t bits = 0;
    unsigned have = 0;
    auto to = out.begin();
    for (const char c : text) {
      const std::size_t digit = base64_digits.find(c);
      if (digit == base64_digits.npos)
        return false;
      bits = (bits << 6) | static_cast<std::uint32_t>(digit);
      have += 6;
      if (have >= 8) {
        have -= 8;
        *to++ = static_cast<std::byte>(bits >> have);
        bits &= (1u << have) - 1;
      }
    }
    return bits == 0; // what is over is zeros, or two lines would say the same
  }
  [[nodiscard]] bool ended() const noexcept { return left_.empty(); }

private:
  std::string_view left_;
};

// The run that goes through `kib` more, in no more memory than `today` has.
argon2_cost cost_of(std::uint64_t kib, const argon2_cost& today) noexcept {
  constexpr std::uint64_t least = 8; // that a cost can have
  if (kib < least)
    return {0, 0, 0};
  const std::uint64_t passes = (kib + today.memory_kib - 1) / today.memory_kib;
  return {.memory_kib = static_cast<std::uint32_t>(std::max(least, kib / passes)),
          .passes = static_cast<std::uint32_t>(passes)};
}

// Whether a check does that much, for a line that may be damaged.
constexpr bool affordable(const argon2_cost& cost) noexcept {
  constexpr argon2_cost most = passphrase_box::most_allowed();
  return cost.lanes <= most.lanes && cost.blocks() <= most.blocks() &&
         cost.work_kib() <= most.work_kib();
}

} // namespace

const detail::accepted_cost& detail::cost_for_lines(const accepted_cost& asked) {
  if (!affordable(asked.cost))
    raise<invalid_argument>(error::cost_too_high);
  return asked;
}

void kept_password::add(std::string_view more) noexcept {
  VTR_ASSERT(more.size() <= text_.size() - size_);
  std::ranges::copy(more, text_.begin() + static_cast<std::ptrdiff_t>(size_));
  size_ += more.size();
}
void kept_password::add(std::uint32_t number) noexcept {
  char digits[most_digits];
  std::size_t at = most_digits;
  do {
    digits[--at] = static_cast<char>('0' + number % 10);
    number /= 10;
  } while (number != 0);
  add(std::string_view(&digits[at], most_digits - at));
}
void kept_password::add_base64(std::span<const std::byte> bytes) noexcept {
  std::uint32_t bits = 0;
  unsigned have = 0;
  for (const std::byte one : bytes) {
    bits = (bits << 8) | std::to_integer<std::uint32_t>(one);
    have += 8;
    while (have >= 6) {
      have -= 6;
      add(base64_digits.substr((bits >> have) & 63, 1));
    }
  }
  if (have != 0)
    add(base64_digits.substr((bits << (6 - have)) & 63, 1));
}

void password_making::refuse_empty(input typed) {
  if (typed.size() == 0)
    raise<invalid_argument>(error::empty_passphrase);
}
password_making::password_making(input typed, const detail::accepted_cost& cost, const salt& drawn)
    : salt_(drawn), start_(new_hash_size, typed, drawn, detail::cost_for_lines(cost).cost) {
  refuse_empty(typed);
}
bool password_making::take(argon2id_run& run) noexcept {
  secret<new_hash_size> hash;
  run.result(hash.view());
  const argon2_cost& cost = start_.cost();
  line_ = {};
  line_.add(beginning);
  line_.add(cost.memory_kib);
  line_.add(",t=");
  line_.add(cost.passes);
  line_.add(",p=");
  line_.add(cost.lanes);
  line_.add("$");
  line_.add_base64(salt_);
  line_.add("$");
  line_.add_base64(hash.view());
  return false;
}

password_checking::parts password_checking::read(std::string_view kept, const argon2_cost& today) {
  parts out{.cost = today,
            .salt = {},
            .hash = {},
            .salt_size = 16,
            .hash_size = new_hash_size,
            .there = !kept.empty()};
  if (!out.there)
    return out;
  reader from(kept);
  argon2_cost& cost = out.cost;
  if (!(from.word(beginning) && from.number(cost.memory_kib) && from.word(",t=") &&
        from.number(cost.passes) && from.word(",p=") && from.number(cost.lanes) && from.word("$") &&
        from.base64(out.salt, 8, out.salt_size) && from.word("$") &&
        from.base64(out.hash, 16, out.hash_size) && from.ended() && cost.valid()) ||
      // Nobody makes others. So nearly every line that was cut in its result is told, whose user
      // would hear for ever that the password is wrong; one cut to 24 bytes is not, nor one in
      // sixteen of those cut to 16.
      out.hash_size % 8 != 0)
    raise<malformed_data>(error::not_a_kept_password);
  if (!affordable(cost))
    raise<malformed_data>(error::kept_too_costly);
  return out;
}
password_checking::password_checking(login&& what, const detail::accepted_cost& today)
    : password_checking(what.typed,
                        read(as_text(what.kept.view()), detail::cost_for_lines(today).cost),
                        today.cost) {}
password_checking::password_checking(input typed, const parts& kept, const argon2_cost& today)
    : start_(kept.hash_size, typed, std::span(kept.salt).first(kept.salt_size), kept.cost),
      rest_{0, 0, 0}, hash_(kept.hash), hash_size_(kept.hash_size), there_(kept.there),
      outdated_(kept.cost.memory_kib < today.memory_kib ||
                kept.cost.work_kib() < today.work_kib()) {
  if (kept.cost.work_kib() < today.work_kib())
    rest_ = cost_of(today.work_kib() - kept.cost.work_kib(), today);
}
bool password_checking::take(argon2id_run& run) noexcept {
  if (paying_)
    return false;
  secret<64> found;
  const auto hash = found.view().first(hash_size_);
  run.result(hash);
  bool same = equal(hash, std::span(hash_).first(hash_size_));
  detail::declassify(same); // it is the answer
  right_ = same && there_;
  if (right_ || !rest_.valid())
    return false;
  start_ = argon2id_start(new_hash_size, {}, std::span(hash_).first(16), rest_);
  paying_ = true;
  return true;
}

} // namespace vtr::crypto
