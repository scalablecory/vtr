// Compiled only in the freestanding profile: the calls of x509-crypto, which are templates that
// no compiled library instantiates, on the preset's pointer width.
#include <cstddef>
#include <span>
#include <string_view>
#include <vtr/random/entropy.hpp>
#include <vtr/x509-crypto/chain.hpp>
#include <vtr/x509-crypto/own_certificate.hpp>
#include <vtr/x509-crypto/signed_by.hpp>

namespace {

// Stands for a board's generator; it always fails, so nothing can be made with it.
struct no_chance {
  static bool fill(std::span<std::byte>) noexcept { return false; }
};
static_assert(vtr::random::entropy_source<no_chance>);

} // namespace

bool x509_probe(std::span<const std::span<const std::byte>> sent,
                std::span<const vtr::x509::certificate> trusted, std::string_view host);
bool x509_probe(std::span<const std::span<const std::byte>> sent,
                std::span<const vtr::x509::certificate> trusted, std::string_view host) {
  using vtr::x509_crypto::own_certificate;
  const auto now = vtr::x509_crypto::judged_at::seconds_since_1970(1'800'000'000);
  const bool chain = vtr::x509_crypto::verify_chain_for(host, sent, trusted, now).has_value();
  const bool text = vtr::x509_crypto::signed_by(trusted[0], host, sent[0]).has_value();
  no_chance chance;
  const auto key = own_certificate::key::generate(chance);
  const own_certificate mine(host, key, chance);
  return chain && text && !vtr::x509_crypto::fingerprint(mine.der()).view().empty();
}
