// A device in the cellar makes its own certificate when it starts for the first time, and is
// the same device each time after that. A laptop that has seen it once knows it again.
#include <algorithm>
#include <cstddef>
#include <exception>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/random/system.hpp>
#include <vtr/secrets/system.hpp>
#include <vtr/x509-crypto/own_certificate.hpp>

namespace secrets = vtr::secrets;
using vtr::random::system_source;
using vtr::x509_crypto::fingerprint;
using vtr::x509_crypto::own_certificate;

// guide: keep
struct identity {
  own_certificate::key key; // TLS signs with it; nobody else may have it
  std::vector<std::byte> certificate;
};

// Made once, and read back in every run after that. Both are in one file, the 32 bytes of the key
// in front: so there is never a key without its certificate, nor one that belongs to another.
identity who_am_i(const std::string& file, system_source& chance) {
  constexpr std::size_t key_size = 32;
  const auto both = secrets::read_or_make(file, [&] {
    const auto key = own_certificate::key::generate(chance);
    const own_certificate mine("heating.local", key, chance);
    secrets::bytes all(key_size + mine.der().size());
    std::ranges::copy(mine.der(), std::ranges::copy(key.view(), all.begin()).out);
    return all;
  });
  const auto key = both.view().first(std::min(key_size, both.size()));
  const auto certificate = both.view().subspan(key.size());
  return {own_certificate::key::from_bytes(key), {certificate.begin(), certificate.end()}};
}
// guide: end

// guide: use
int main() {
  std::string file = "heating.key";
  try {
    file = secrets::path_for("heating", "heating.key"); // the same place from every folder
    system_source chance;
    const identity me = who_am_i(file, chance);
    // What the device shows on its display, and a browser among the certificate's details.
    std::println("SHA-256 {}", fingerprint(me.certificate).view());

    // The laptop kept this at the first visit, after somebody had compared it.
    const fingerprint known(me.certificate);
    const auto say = [&](std::string_view who, std::span<const std::byte> shown) {
      const bool same = fingerprint(shown) == known;
      std::println("{}: {}", who, same ? "the known certificate" : "STRANGER");
    };
    say("the device", me.certificate);
    const own_certificate other("heating.local", own_certificate::key::generate(chance), chance);
    say("another of that name", other.der());
  } catch (const std::exception& e) { // others can read it, a key that is none, no random bytes
    std::println(stderr, "{}: {}", file, e.what());
    return 1;
  }
}
// guide: end
