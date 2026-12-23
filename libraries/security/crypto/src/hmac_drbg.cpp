// HMAC_DRBG with SHA-256 (SP 800-90A Rev. 1, 10.1.2). See hmac_drbg.hpp.
#include <algorithm>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/sha2.hpp>

namespace vtr::crypto {

namespace {
using mac = hmac<sha256>;
constexpr std::byte zero[1] = {std::byte{0}};
constexpr std::byte one[1] = {std::byte{1}};
} // namespace

hmac_drbg::hmac_drbg(const hmac_drbg_config& c) noexcept
    : entropy_(c.entropy),
      interval_(std::clamp<std::uint64_t>(c.reseed_interval, 1, max_reseed_interval)),
      prediction_resistance_(c.prediction_resistance) {}

hmac_drbg::hmac_drbg(hmac_drbg&& o) noexcept
    : entropy_(o.entropy_), k_(o.k_), v_(o.v_), counter_(o.counter_), interval_(o.interval_),
      prediction_resistance_(o.prediction_resistance_) {
  o.kill();
}

// The source's K and V are gone; a counter of 0 marks it uninstantiated, so generate and
// reseed refuse instead of running HMAC_DRBG from the all-zero state.
void hmac_drbg::kill() noexcept {
  wipe(k_);
  wipe(v_);
  counter_ = 0;
}

hmac_drbg& hmac_drbg::operator=(hmac_drbg&& o) noexcept {
  if (this != &o) {
    entropy_ = o.entropy_;
    k_ = o.k_;
    v_ = o.v_;
    counter_ = o.counter_;
    interval_ = o.interval_;
    prediction_resistance_ = o.prediction_resistance_;
    o.kill();
  }
  return *this;
}

hmac_drbg::~hmac_drbg() {
  wipe(k_);
  wipe(v_);
}

void hmac_drbg::update(std::span<const std::byte> a, std::span<const std::byte> b,
                       std::span<const std::byte> c) noexcept {
  const bool empty = a.empty() && b.empty() && c.empty();
  for (int round = 0; round < (empty ? 1 : 2); ++round) {
    mac m(k_);
    m.update(v_);
    m.update(round == 0 ? std::span(zero) : std::span(one));
    m.update(a);
    m.update(b);
    m.update(c);
    assign_secret(k_, m.finish());
    assign_secret(v_, mac::mac(k_, v_));
  }
}

std::expected<hmac_drbg, error> hmac_drbg::instantiate(const hmac_drbg_config& config) noexcept {
  hmac_drbg d(config);
  std::array<std::byte, entropy_size + nonce_size> seed{};
  if (!d.entropy_.fill(seed)) {
    wipe(seed);
    return std::unexpected(error::entropy_failure);
  }
  d.k_.fill(std::byte{0});
  d.v_.fill(std::byte{1});
  d.update(seed, config.personalization);
  d.counter_ = 1;
  wipe(seed);
  return d;
}

bool hmac_drbg::reseed(std::span<const std::byte> additional) noexcept {
  if (counter_ == 0) // moved from
    return false;
  std::array<std::byte, entropy_size> seed{};
  if (!entropy_.fill(seed)) {
    wipe(seed);
    return false;
  }
  update(seed, additional);
  counter_ = 1;
  wipe(seed);
  return true;
}

bool hmac_drbg::generate(std::span<std::byte> out, std::span<const std::byte> additional) noexcept {
  if (out.size() > max_request || counter_ == 0) // too long, or moved from
    return false;
  if (prediction_resistance_ || counter_ > interval_) {
    if (!reseed(additional))
      return false;
    additional = {};
  }
  if (!additional.empty())
    update(additional);
  for (std::size_t done = 0; done < out.size();) {
    assign_secret(v_, mac::mac(k_, v_));
    const std::size_t take = std::min(v_.size(), out.size() - done);
    std::copy_n(v_.begin(), take, out.begin() + static_cast<std::ptrdiff_t>(done));
    done += take;
  }
  update(additional);
  ++counter_;
  return true;
}

} // namespace vtr::crypto
