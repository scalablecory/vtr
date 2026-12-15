// The exact decimal's arithmetic: shifts by powers of two and rounding (decimal.hpp).
#include <cstring>
#include <vtr/charconv/detail/decimal.hpp>

namespace vtr::charconv::detail {

void decimal::trim() noexcept {
  while (nd > 0 && digits[nd - 1] == 0)
    --nd;
  if (nd == 0)
    dp = 0;
}

void decimal::assign(std::uint64_t v) noexcept {
  std::uint8_t reversed[20];
  int n = 0;
  while (v > 0) {
    reversed[n++] = static_cast<std::uint8_t>(v % 10);
    v /= 10;
  }
  nd = 0;
  while (n > 0)
    digits[nd++] = reversed[--n];
  dp = nd;
  truncated = false;
  trim();
}

// Divides by 2^k, k <= max_shift: long division, reading digits until the running
// remainder reaches 2^k, then one output digit per input digit, then the remainder's.
void decimal::right_shift(int k) noexcept {
  int read_at = 0;
  int write_at = 0;
  std::uint64_t acc = 0; // the running remainder, under 10 * 2^k
  for (; (acc >> k) == 0; ++read_at) {
    if (read_at >= nd) {
      if (acc == 0) {
        nd = 0;
        dp = 0;
        return;
      }
      while ((acc >> k) == 0) {
        acc *= 10;
        ++read_at;
      }
      break;
    }
    acc = acc * 10 + digits[read_at];
  }
  dp -= read_at - 1;
  const std::uint64_t mask = (std::uint64_t{1} << k) - 1;
  for (; read_at < nd; ++read_at) {
    const std::uint64_t digit = acc >> k;
    acc &= mask;
    digits[write_at++] = static_cast<std::uint8_t>(digit);
    acc = acc * 10 + digits[read_at];
  }
  while (acc > 0) {
    if (write_at == limit) { // a remainder is left: some digit past the limit is not 0
      truncated = true;
      break;
    }
    const std::uint64_t digit = acc >> k;
    acc &= mask;
    digits[write_at++] = static_cast<std::uint8_t>(digit);
    acc *= 10;
  }
  nd = write_at;
  trim();
}

// Multiplies by 2^k, k <= max_shift: digits from the least significant up, written
// `shift_slack` places to the right of where they end, then moved down to the start.
void decimal::left_shift(int k) noexcept {
  int write_at = nd + shift_slack;
  std::uint64_t acc = 0; // the carry into the next digit up
  for (int read_at = nd - 1; read_at >= 0; --read_at) {
    acc += std::uint64_t{digits[read_at]} << k;
    const std::uint64_t quotient = acc / 10;
    digits[--write_at] = static_cast<std::uint8_t>(acc - 10 * quotient);
    acc = quotient;
  }
  while (acc > 0) {
    const std::uint64_t quotient = acc / 10;
    digits[--write_at] = static_cast<std::uint8_t>(acc - 10 * quotient);
    acc = quotient;
  }
  const int added = shift_slack - write_at; // digits more than before
  int count = nd + added;
  std::memmove(digits, digits + write_at, static_cast<std::size_t>(count));
  if (count > limit) {
    for (int i = limit; i < count; ++i)
      if (digits[i] != 0)
        truncated = true;
    count = limit;
  }
  nd = count;
  dp += added;
  trim();
}

void decimal::shift(int k) noexcept {
  if (nd == 0)
    return;
  if (k > 0) {
    for (; k > max_shift; k -= max_shift)
      left_shift(max_shift);
    left_shift(k);
  } else if (k < 0) {
    for (; k < -max_shift; k += max_shift)
      right_shift(max_shift);
    right_shift(-k);
  }
}

bool decimal::should_round_up(int n) const noexcept {
  if (n < 0 || n >= nd)
    return false;
  if (digits[n] == 5 && n + 1 == nd) { // exactly half way, unless digits were dropped
    if (truncated)
      return true;
    return n > 0 && digits[n - 1] % 2 == 1;
  }
  return digits[n] >= 5;
}

std::uint64_t decimal::rounded_integer() const noexcept {
  if (dp > 20)
    return ~std::uint64_t{0};
  std::uint64_t n = 0;
  int i = 0;
  for (; i < dp && i < nd; ++i)
    n = n * 10 + digits[i];
  for (; i < dp; ++i)
    n *= 10;
  if (should_round_up(dp))
    ++n;
  return n;
}

void decimal::round_down(int n) noexcept {
  if (n < 0 || n >= nd)
    return;
  nd = n;
  trim();
}

void decimal::round_up(int n) noexcept {
  if (n < 0 || n >= nd)
    return;
  for (int i = n - 1; i >= 0; --i) {
    if (digits[i] < 9) {
      ++digits[i];
      nd = i + 1;
      return;
    }
  }
  digits[0] = 1; // all nines: 0.99..9 rounds to 1.0, one place up
  nd = 1;
  ++dp;
}

void decimal::round(int n) noexcept {
  if (should_round_up(n))
    round_up(n);
  else
    round_down(n);
}

} // namespace vtr::charconv::detail
