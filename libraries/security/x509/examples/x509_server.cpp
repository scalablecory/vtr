// A server has sent its certificates. Is it the one that was asked for?
#include "chain.hpp" // certificates made for this example: leaf(), intermediate(), root()
#include <expected>
#include <print>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/x509-crypto/verifier.hpp>
#include <vtr/x509/path.hpp>

namespace x509 = vtr::x509;

// guide: check
// `sent` as the server sent them, its own first; `now` in seconds since 1970, UTC.
[[nodiscard]] x509::result<void> check(std::string_view host, std::span<const x509::bytes> sent,
                                       std::span<const x509::certificate> trusted,
                                       x509::der::seconds now) {
  const auto wanted = x509::reference_identity::from_host(host);
  if (!wanted)
    return std::unexpected(wanted.error());
  vtr::x509_crypto::verifier signatures;
  const auto path = x509::verify_chain(sent, trusted, now, *wanted, signatures);
  if (!path)
    return std::unexpected(path.error());
  return {};
}
// guide: end

// guide: cases
void say(std::string_view what, x509::result<void> answer) {
  std::println("{}: {}", what, answer ? "trusted" : x509::to_string(answer.error()));
}

int main() {
  const auto root = x509::parse_trust_anchor(x509::example::root()); // whom you believe
  if (!root)
    return 1;
  const std::span trusted(&*root, 1);
  const x509::bytes sent[] = {x509::example::leaf(), x509::example::intermediate()};
  const auto now = x509::example::now; // a program asks its clock
  const auto later = now + 3650 * std::int64_t{86400};

  say("www.example.com", check("www.example.com", sent, trusted, now));
  say("example.org", check("example.org", sent, trusted, now));
  say("ten years later", check("www.example.com", sent, trusted, later));
  say("the middle one not sent", check("www.example.com", std::span(sent).first(1), trusted, now));
  say("nobody trusted", check("www.example.com", sent, {}, now));

  std::vector<std::byte> forged(sent[0].begin(), sent[0].end());
  forged[15] ^= std::byte{1}; // one bit of its serial number
  const x509::bytes with_forged[] = {forged, sent[1]};
  say("one bit changed", check("www.example.com", with_forged, trusted, now));
}
// guide: end
