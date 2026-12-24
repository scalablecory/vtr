// A server has sent its certificates. Is it the one that was asked for?
#include "chain.hpp" // certificates made for this example: leaf(), intermediate(), root()
#include <print>
#include <span>
#include <string_view>
#include <vtr/x509-crypto/verifier.hpp>
#include <vtr/x509/path.hpp>

namespace x509 = vtr::x509;

// guide: check
// `sent` as the server sent them, its own first; `now` in seconds since 1970, UTC.
std::string_view check(std::string_view host, std::span<const x509::bytes> sent,
                       std::span<const x509::certificate> trusted, x509::der::seconds now) {
  const auto wanted = x509::reference_identity::from_host(host);
  if (!wanted)
    return x509::to_string(wanted.error());
  vtr::x509_crypto::verifier signatures;
  const auto path = x509::verify_chain(sent, trusted, now, *wanted, signatures);
  return path ? "trusted" : x509::to_string(path.error());
}
// guide: end

// guide: cases
int main() {
  const auto root = x509::parse_trust_anchor(x509::example::root()); // whom you believe
  if (!root)
    return 1;
  const std::span trusted(&*root, 1);
  const x509::bytes sent[] = {x509::example::leaf(), x509::example::intermediate()};
  const auto now = x509::example::now; // a program asks its clock

  std::println("www.example.com: {}", check("www.example.com", sent, trusted, now));
  std::println("example.org: {}", check("example.org", sent, trusted, now));
  std::println("ten years later: {}",
               check("www.example.com", sent, trusted, now + 3650 * std::int64_t{86400}));
  std::println("the middle one not sent: {}",
               check("www.example.com", std::span(sent).first(1), trusted, now));
  std::println("nobody trusted: {}", check("www.example.com", sent, {}, now));
}
// guide: end
