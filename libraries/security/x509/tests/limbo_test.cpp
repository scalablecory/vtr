// The x509-limbo suite (github.com/C2SP/x509-limbo, commit 0684186, 2026-12-08), trimmed by
// tools/x509-certs/limbo.py into tests/limbo/limbo.txt: every case is run through
// verify_chain with vtr::crypto verifying the signatures (x509-crypto; each check
// cross-checked with OpenSSL when libcrypto is found), and its result printed by id. Cases
// outside the profile carry a skip reason and are listed, not run. The test fails if any
// case that runs disagrees with limbo's expected result.
#include "support.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/x509/path.hpp>

using namespace vtr::x509;
using namespace vtr::x509::testing;

namespace {

struct limbo_case {
  std::string id, expected, skip, peer_name;
  der::seconds time = 0;
  bool has_time = false;
  long max_depth = -1;
  // The keyUsage the case requires of the leaf (only digitalSignature occurs); none by
  // default, as limbo's harnesses check none.
  std::uint16_t key_usage = 0;
  std::vector<std::vector<std::byte>> trusted, untrusted;
  std::vector<std::byte> peer;
};

std::vector<std::byte> base64(const std::string& s) {
  static const std::string alphabet =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::vector<std::byte> out;
  unsigned acc = 0;
  int bits = 0;
  for (char c : s) {
    if (c == '=')
      break;
    const auto v = alphabet.find(c);
    if (v == std::string::npos)
      continue;
    acc = (acc << 6) | static_cast<unsigned>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<std::byte>((acc >> bits) & 0xff));
    }
  }
  return out;
}

std::vector<limbo_case> load() {
  std::ifstream in(std::string(VTR_X509_LIMBO) + "/limbo.txt");
  std::vector<limbo_case> cases;
  limbo_case cur;
  std::string line;
  auto flush = [&] {
    if (!cur.id.empty())
      cases.push_back(std::move(cur));
    cur = limbo_case{};
  };
  while (std::getline(in, line)) {
    if (line.empty()) {
      flush();
      continue;
    }
    if (line[0] == '#')
      continue;
    const auto eq = line.find(" = ");
    if (eq == std::string::npos)
      continue;
    const std::string k = line.substr(0, eq), v = line.substr(eq + 3);
    if (k == "id")
      cur.id = v;
    else if (k == "expected")
      cur.expected = v;
    else if (k == "skip")
      cur.skip = v;
    else if (k == "peer_name")
      cur.peer_name = v;
    else if (k == "time") {
      cur.time = std::stoll(v);
      cur.has_time = true;
    } else if (k == "max_depth")
      cur.max_depth = std::stol(v);
    else if (k == "key_usage")
      cur.key_usage = v == "digitalSignature" ? key_usage::digital_signature : 0xffff;
    else if (k == "trusted")
      cur.trusted.push_back(base64(v));
    else if (k == "untrusted")
      cur.untrusted.push_back(base64(v));
    else if (k == "peer")
      cur.peer = base64(v);
  }
  flush();
  return cases;
}

// A case without a validation time is checked at the suite's commit date (limbo says
// "now"; a fixed time keeps the run reproducible).
constexpr der::seconds limbo_now = der::days_from_civil(2026, 12, 8) * 86400;

std::string run(const limbo_case& c, checked_verifier& v) {
  std::vector<certificate> anchors;
  for (const auto& t : c.trusted) {
    auto a = parse_trust_anchor(t);
    if (a) // an anchor that does not parse is not in the store
      anchors.push_back(*a);
  }
  std::vector<bytes> chain{c.peer};
  for (const auto& u : c.untrusted)
    chain.push_back(u);
  auto id = reference_identity::none();
  if (!c.peer_name.empty()) {
    const auto colon = c.peer_name.find(':');
    auto r = reference_identity::from_host(std::string_view(c.peer_name).substr(colon + 1));
    if (!r)
      return std::string(to_string(r.error()));
    id = *r;
  }
  verify_options o;
  o.leaf_key_usage = c.key_usage;
  if (c.max_depth >= 0)
    o.max_intermediates = static_cast<std::size_t>(c.max_depth);
  auto r = verify_chain<64>(chain, anchors, c.has_time ? c.time : limbo_now, id, v, o);
  return r ? "ok" : std::string(to_string(r.error()));
}

} // namespace

TEST_CASE("limbo: every case in the profile gets limbo's expected result") {
  checked_verifier v;
  const auto cases = load();
  REQUIRE(cases.size() > 500);
  std::size_t pass = 0, fail = 0, skip = 0;
  std::map<std::string, std::size_t> reasons;
  for (const auto& c : cases) {
    if (!c.skip.empty()) {
      ++skip;
      ++reasons[c.skip];
      std::printf("limbo %s: skip (%s)\n", c.id.c_str(), c.skip.c_str());
      continue;
    }
    const auto got = run(c, v);
    const bool ok = (got == "ok") == (c.expected == "SUCCESS");
    if (ok) {
      ++pass;
      std::printf("limbo %s: pass (%s)\n", c.id.c_str(), got.c_str());
    } else {
      ++fail;
      std::printf("limbo %s: FAIL (expected %s, got %s)\n", c.id.c_str(), c.expected.c_str(),
                  got.c_str());
    }
  }
  std::printf("limbo: %zu pass, %zu fail, %zu skip\n", pass, fail, skip);
  for (const auto& [why, n] : reasons)
    std::printf("limbo: skipped %zu: %s\n", n, why.c_str());
  std::printf("limbo: %zu signature checks by vtr::crypto, %zu accepted; %zu cross-checked "
              "with OpenSSL, %zu disagreements\n",
              v.calls, v.accepted, v.cross_checked, v.disagreements);
  CHECK_EQ(fail, 0u);
  CHECK(v.accepted > 0);
  CHECK_EQ(v.disagreements, 0u);
}
