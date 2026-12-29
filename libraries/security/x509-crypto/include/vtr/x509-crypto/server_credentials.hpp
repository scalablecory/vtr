// What a server shows to those who ask it over TLS: the certificates that an authority gave it,
// and the private key of the first, from the texts of the two files that an ACME client such as
// certbot writes (fullchain.pem and privkey.pem).
//
//   x509_crypto::server_credentials mine;
//   if (const auto read = mine.read(chain_text, key_text, now); !read)
//     tell(read.error().in_key() ? "privkey.pem" : "fullchain.pem", read.error().line,
//          read.error().text);
//
// What a server could not serve with is refused here, before its first client: a key of another
// certificate, one that TLS cannot sign with, a certificate that has ended. Whether browsers
// believe the authority is theirs to say.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/secret.hpp>
#include <vtr/x509-crypto/chain.hpp>
#include <vtr/x509/certificate.hpp>
#include <vtr/x509/hostname.hpp>
#include <vtr/x509/pem_chain.hpp>
#include <vtr/x509/private_key.hpp>

namespace vtr::x509_crypto {

// What is wrong with two texts that are no credentials.
enum class credentials_refusal : std::uint8_t {
  certificate_text, // no certificates that are read here: x509::read_pem_chain's refusal
  key_text,         // no key that is read here: x509::read_p256_key's
  other_kind,       // the first certificate is for a key that is not on P-256
  other_key,        // the key belongs to none of the certificates
  not_first,        // it belongs to one, which does not stand first
  ended,            // the first certificate has run out
};

// Why two texts are no credentials, for a person who has the files.
struct credentials_error {
  credentials_refusal why;
  std::size_t line = 1;               // of the text that it is about, from 1
  std::string_view text = {};         // a sentence: static, and nothing of the key is in it
  x509::der::seconds last_second = 0; // for `ended`: until when it was good, since 1970

  // Whether it is about the key's text, and not about the certificates'.
  [[nodiscard]] bool in_key() const noexcept {
    return why == credentials_refusal::key_text || why == credentials_refusal::other_key;
  }
};

// How the certificates of a server stand behind each other. Many programs that ask a server look
// for a signer nowhere but in what it sends them, and refuse one whose chain is not in_a_row.
enum class chain_order : std::uint8_t {
  in_a_row,
  lacks_signer, // that of who signed the server's own is not there: fullchain.pem has it
  mixed_up,     // one is missing further up, stands at another place, or has nothing to do here
};

// It does not move: chain() and leaf() look into it. The key is wiped when it goes.
class server_credentials {
public:
  static constexpr std::size_t most_certificates = 8;
  static constexpr std::size_t most_bytes = 12 * 1024; // of all certificates, in DER

  server_credentials() = default;
  server_credentials(const server_credentials&) = delete;
  server_credentials& operator=(const server_credentials&) = delete;

  // Takes both, or neither: after an error it holds nothing. `chain` has the server's own
  // certificate first, then those that signed it; each may have other text around it. Without
  // `now`, on a machine that does not know the time, nobody asks whether the certificate has
  // ended. The texts are read during the call; the key's is the caller's to wipe.
  [[nodiscard]] std::expected<void, credentials_error>
  read(std::string_view chain, std::string_view key, std::optional<judged_at> now) noexcept {
    const auto taken = take(chain, key, now);
    if (!taken) {
      count_ = 0;
      leaf_ = {};
      crypto::wipe(key_.view());
    }
    return taken;
  }

  // As TLS takes them: DER, the server's own first. Empty before `read`.
  [[nodiscard]] std::span<const x509::bytes> chain() const noexcept {
    return std::span(chain_).first(count_);
  }
  // The private key, big-endian. Whoever sees it is the server.
  [[nodiscard]] std::span<const std::byte, 32> key() const noexcept { return key_.view(); }
  // The server's own certificate: its names, and its dates in seconds since 1970.
  [[nodiscard]] const x509::certificate& leaf() const noexcept { return leaf_; }
  // Whether it is good for `host`, a name or an address without a port.
  [[nodiscard]] bool is_for(std::string_view host) const noexcept {
    const auto asked = x509::reference_identity::from_host(host);
    return asked && x509::match_host(leaf_, *asked).has_value();
  }
  // Whether each certificate was signed by the one behind it, by their names. The last one's signer
  // is not in the file, and is one that programs know.
  [[nodiscard]] chain_order order() const noexcept {
    if (count_ == 0 || leaf_.self_issued())
      return chain_order::in_a_row;
    if (count_ == 1)
      return chain_order::lacks_signer;
    if (!stands_at(leaf_.issuer, 1))
      return stands_behind(leaf_.issuer, 1) ? chain_order::mixed_up : chain_order::lacks_signer;
    for (std::size_t i = 1; i + 1 < count_; ++i) {
      const auto one = x509::parse_trust_anchor(chain_[i]);
      if (!one || one->self_issued() || !stands_at(one->issuer, i + 1))
        return chain_order::mixed_up;
    }
    return chain_order::in_a_row;
  }

private:
  using scheme = crypto::ecdsa_p256_sha256;

  // Whether the certificate at `i` is the one of who has this name.
  bool stands_at(x509::bytes name, std::size_t i) const noexcept {
    const auto one = x509::parse_trust_anchor(chain_[i]);
    return one && x509::der::equal(one->subject, name);
  }
  bool stands_behind(x509::bytes name, std::size_t i) const noexcept {
    while (++i < count_)
      if (stands_at(name, i))
        return true;
    return false;
  }

  std::expected<void, credentials_error> take(std::string_view chain, std::string_view key,
                                              std::optional<judged_at> now) noexcept {
    using enum credentials_refusal;
    const auto count = x509::read_pem_chain(chain, room_, chain_);
    if (!count)
      return refuse(certificate_text, count.error().line, describe(count.error()));
    count_ = *count;
    const auto leaf = x509::parse(chain_[0]);
    if (!leaf)
      return refuse(certificate_text, 1,
                    "the first certificate is an authority's of an old kind: the server's own "
                    "must come first");
    leaf_ = *leaf;
    if (const auto read = x509::read_p256_key(key, key_.view()); !read)
      return refuse(key_text, read.error().line, describe(read.error()));
    const auto signer = scheme::signer::from_private(key_.view());
    if (!signer)
      return refuse(key_text, 1, describe(x509::key_error{x509::key_refusal::damaged}));
    const auto belongs = [&](const x509::certificate& one) {
      return std::ranges::equal(one.key.key, signer->public_key());
    };
    if (!belongs(leaf_)) {
      for (const x509::bytes der : this->chain().subspan(1))
        if (const auto other = x509::parse_trust_anchor(der); other && belongs(*other))
          return refuse(not_first, 1,
                        "the key belongs to a later certificate of this file: the server's own "
                        "must come first, then those that signed it");
      if (leaf_.key.algorithm != x509::key_algorithm::ec_p256)
        return refuse(other_kind, 1,
                      "this certificate is for a key of another kind than the server signs with, "
                      "which is one on the curve P-256: ask for it again with such a key");
      return refuse(other_key, 1,
                    "this key does not belong to the certificate: each new certificate has a "
                    "key of its own, so take both files from one place");
    }
    if (now && now->seconds() > leaf_.not_after)
      return refuse(ended, 1, "this certificate has ended: a new one is needed", leaf_.not_after);
    return {};
  }
  static std::unexpected<credentials_error> refuse(credentials_refusal why, std::size_t line,
                                                   std::string_view text,
                                                   x509::der::seconds last_second = 0) noexcept {
    return std::unexpected(credentials_error{why, line, text, last_second});
  }

  std::array<std::byte, most_bytes> room_{};
  std::array<x509::bytes, most_certificates> chain_{}; // look into room_
  std::size_t count_ = 0;
  x509::certificate leaf_{}; // of chain_[0]; looks into room_
  crypto::secret<32> key_;
};

} // namespace vtr::x509_crypto
