// An authority that signs a certificate for any name and any dates, for the servers of a
// made_up_network. Only who is given its root() trusts it. Its keys follow from a seed, so
// everybody has them.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/net/testing/made_up_chance.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/x509/der.hpp>

namespace vtr::net::testing {

// The authority, and the one key of all servers whose certificates it signs.
class test_authority {
public:
  using signer = crypto::ecdsa_p256_sha256::signer;

  // `name` is its own, up to 64 ASCII characters.
  test_authority(std::uint64_t seed, std::string_view name);

  // Its own certificate, which it signed itself, in DER. Good at every date.
  [[nodiscard]] std::span<const std::byte> root() const noexcept { return root_; }
  // The certificate of a web server for `host`, a DNS name or an address as text, in DER, from
  // one second since 1970 to another. The server has the key server_key().
  [[nodiscard]] std::vector<std::byte> issue(std::string_view host, x509::der::seconds from,
                                             x509::der::seconds to);
  [[nodiscard]] const signer& server_key() const noexcept { return server_key_; }
  // The same as files, in PEM: the certificate and behind it the authority's own, and the key.
  [[nodiscard]] certificate_files files_for(std::string_view host, x509::der::seconds from,
                                            x509::der::seconds to);

private:
  using secret = std::array<std::byte, 32>;
  secret new_key();
  std::vector<std::byte> sign(std::span<const std::byte> tbs);

  made_up_chance chance_;
  std::string name_;
  signer key_;
  secret server_secret_;
  signer server_key_;
  std::vector<std::byte> root_;
};

} // namespace vtr::net::testing
