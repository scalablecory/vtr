// A server has sent its certificates. Are they good, for the name that was asked for, now?
#include "chain.hpp" // certificates made for this example: leaf(), intermediate(), root()
#include <chrono>
#include <print>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/x509-crypto/chain.hpp>

namespace x509 = vtr::x509;
using namespace std::chrono;

// guide: cases
int main() {
  const auto root = x509::parse_trust_anchor(x509::example::root()); // whom you believe
  if (!root)
    return 1;
  const std::span trusted(&*root, 1);
  const x509::bytes sent[] = {x509::example::leaf(), x509::example::intermediate()};
  const sys_days now = 2026y / December / 24; // a program asks its clock

  const auto check = [](std::string_view what, std::string_view host,
                        std::span<const x509::bytes> chain,
                        std::span<const x509::certificate> anchors, sys_seconds time) {
    const auto answer = vtr::x509_crypto::verify_chain_for(host, chain, anchors, time);
    if (answer)
      std::println("{}: good", what);
    else // counted as the server sent them; one more than it sent is yours
      std::println("{}: certificate {}: {}", what, answer.error().at + 1,
                   x509::to_string(answer.error().why));
  };
  check("www.example.com", "www.example.com", sent, trusted, now);
  check("example.org", "example.org", sent, trusted, now);
  check("ten years later", "www.example.com", sent, trusted, now + years(10));
  check("the second one not sent", "www.example.com", std::span(sent).first(1), trusted, now);
  check("nobody trusted", "www.example.com", sent, {}, now);

  std::vector<std::byte> forged(sent[0].begin(), sent[0].end());
  forged[15] ^= std::byte{1}; // one bit of its serial number
  const x509::bytes with_forged[] = {forged, sent[1]};
  check("one bit changed", "www.example.com", with_forged, trusted, now);
}
// guide: end
