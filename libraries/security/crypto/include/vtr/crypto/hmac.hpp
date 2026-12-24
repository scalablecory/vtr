// HMAC (RFC 2104, FIPS 198-1) over any crypto::hash, and HKDF (RFC 5869) on top of it.
//
// An hmac object holds the inner and outer hash states already keyed, so one key MACs
// many messages for the cost of the message (TLS's Finished and ticket MACs, the DRBG).
// Copying it forks the running MAC. The keyed states are secrets: the hash types wipe
// themselves when they die.
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <span>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/concepts.hpp>
#include <vtr/crypto/detail/declassify.hpp>
#include <vtr/crypto/input.hpp>

namespace vtr::crypto {

template <hash H>
class hmac {
public:
  static constexpr std::size_t digest_size = H::digest_size;
  using tag = digest_of<H>;

  // A key longer than the hash's block is hashed first (RFC 2104 section 2).
  explicit hmac(std::span<const std::byte> key) noexcept {
    std::byte block[H::block_size] = {};
    if (key.size() > H::block_size) {
      const auto k = H::hash(key);
      std::copy(k.begin(), k.end(), block);
    } else {
      std::copy(key.begin(), key.end(), block);
    }
    std::byte pad[H::block_size];
    for (std::size_t i = 0; i < H::block_size; ++i)
      pad[i] = block[i] ^ std::byte{0x36};
    inner_.update(pad);
    for (std::size_t i = 0; i < H::block_size; ++i)
      pad[i] = block[i] ^ std::byte{0x5c};
    outer_.update(pad);
    wipe(pad);
    wipe(block);
  }

  void update(std::span<const std::byte> in) noexcept { inner_.update(in); }

  // The tag of everything updated so far; the object can continue.
  [[nodiscard]] tag finish() const noexcept {
    auto ih = inner_.finish();
    H o = outer_;
    o.update(ih);
    wipe(ih);
    return o.finish();
  }

  static tag mac(std::span<const std::byte> key, std::span<const std::byte> msg) noexcept {
    hmac m(key);
    m.update(msg);
    return m.finish();
  }
  // The same where the secret, the message or both are text.
  template <class S, class M>
    requires((text<S> || text<M>) && std::convertible_to<const S&, input> &&
             std::convertible_to<const M&, input>)
  static tag mac(const S& secret, const M& msg) noexcept {
    return mac(input(secret).view(), input(msg).view());
  }

  // Whether `sent` is the tag of `msg` under `secret`, in a time that does not say how much of
  // it is right. False for an empty secret, with which anybody makes tags, and for a tag of
  // another length than `digest_size`, a shortened one too.
  [[nodiscard]] static bool verify(input secret, input msg, input sent) noexcept {
    if (secret.size() == 0)
      return false;
    tag right = mac(secret.view(), msg.view());
    bool good = equal(right, sent.view());
    wipe(right); // whoever sent a wrong tag must not find the right one
    detail::declassify(good);
    return good;
  }

private:
  H inner_{};
  H outer_{};
};

// HKDF-Extract (RFC 5869 2.2): PRK = HMAC(salt, IKM). An empty salt is a block of zeros
// of the hash's length, which HMAC's zero padding makes the same as an empty key.
template <hash H>
[[nodiscard]] digest_of<H> hkdf_extract(std::span<const std::byte> salt,
                                        std::span<const std::byte> ikm) noexcept {
  return hmac<H>::mac(salt, ikm);
}

// HKDF-Expand (RFC 5869 2.3): fills `out` (at most 255 hash lengths; false, with `out`
// untouched, beyond that).
template <hash H>
[[nodiscard]] bool hkdf_expand(std::span<const std::byte> prk, std::span<const std::byte> info,
                               std::span<std::byte> out) noexcept {
  if (out.size() > 255 * H::digest_size)
    return false;
  const hmac<H> keyed(prk);
  digest_of<H> t{};
  std::size_t done = 0;
  for (unsigned i = 1; done < out.size(); ++i) {
    hmac<H> m = keyed;
    if (i > 1)
      m.update(t);
    m.update(info);
    const std::byte counter[1] = {static_cast<std::byte>(i)};
    m.update(counter);
    assign_secret(t, m.finish());
    const std::size_t take = std::min(t.size(), out.size() - done);
    std::copy_n(t.begin(), take, out.begin() + static_cast<std::ptrdiff_t>(done));
    done += take;
  }
  wipe(t);
  return true;
}

} // namespace vtr::crypto
