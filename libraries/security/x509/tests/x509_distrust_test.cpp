// What is distrusted whoever signed it: the parser of Windows' list, over lists of our own
// making, and verify_chain with a verifier that distrusts.
#include "support.hpp"
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/x509/distrust_list.hpp>
#include <vtr/x509/path.hpp>
#include <vtr/x509/pem.hpp>
#include <vtr/x509/system_trust.hpp>
#include <vtr/x509/testing/made_list.hpp>

using namespace vtr;
using namespace vtr::x509;
using namespace vtr::x509::testing;
using octets = made_list::octets;

namespace {

octets hash(std::size_t length, int first) {
  octets out(length, std::byte{0x5a});
  out[0] = static_cast<std::byte>(first);
  return out;
}

// From a copy of exactly its size, so that ASan sees a read past the end.
std::string read(const made_list& list) {
  const auto all = list.bytes();
  const std::unique_ptr<std::byte[]> exact(new std::byte[all.size()]);
  std::memcpy(exact.get(), all.data(), all.size());
  const auto got = distrust_list::parse({exact.get(), all.size()});
  return got ? std::to_string(got->size()) : std::string(to_string(got.error()));
}

// Distrusts the certificates of these names.
struct refusing : accept_all {
  std::vector<bytes> refused;
  [[nodiscard]] bool distrusts(const certificate& cert) const {
    for (const bytes one : refused)
      if (der::equal(one, cert.der))
        return true;
    return false;
  }
};

// "ok" or the error, then the certificate that it is about or the anchor.
std::string judge(std::initializer_list<const char*> peer, std::initializer_list<const char*> roots,
                  std::initializer_list<const char*> refused, der::seconds at_time = now) {
  refusing v;
  for (const char* name : refused)
    v.refused.push_back(der_of(name));
  std::vector<bytes> chain;
  for (const char* name : peer)
    chain.push_back(der_of(name));
  std::vector<certificate> anchors;
  for (const char* name : roots)
    anchors.push_back(*parse_trust_anchor(der_of(name)));
  std::size_t at = 99;
  const auto path = verify_chain(chain, anchors, at_time,
                                 *reference_identity::from_host("example.com"), v, {}, &at);
  return path ? "ok" : std::string(to_string(path.error())) + " " + std::to_string(at);
}

struct says : system_trust {
  bool answer;
  explicit says(bool a) : answer(a) {}
  [[nodiscard]] bool distrusts(const certificate&) const noexcept override { return answer; }
};

} // namespace

TEST_CASE("distrust: a list names its hashes, each length of them, and no other") {
  const made_list made{
      .entries = {hash(16, 1), hash(20, 2), hash(32, 3), hash(48, 4), hash(64, 5)}};
  const auto all = made.bytes();
  const auto list = distrust_list::parse(all);
  REQUIRE(list.has_value());
  CHECK_EQ(list->size(), 5u);
  for (const auto& entry : made.entries)
    CHECK(list->names(entry));
  CHECK(!list->names(hash(16, 2)));
  CHECK(!list->names(hash(20, 1)));
  // The start of an entry is not the entry, nor is one with more behind it.
  CHECK(!list->names(bytes(made.entries[2]).first(16)));
  CHECK(!list->names({}));
  CHECK(!distrust_list().names({}));
  CHECK_EQ(distrust_list().size(), 0u);
}

TEST_CASE("distrust: what may be left out, and what stands beside an entry") {
  CHECK_EQ(read({}), "0");
  CHECK_EQ(read({.bare = true}), "0");
  CHECK_EQ(read({.entries = {hash(16, 1)}, .bare = true}), "1");
  CHECK_EQ(read({.entries = {hash(16, 1), hash(48, 1)}, .attributes = true}), "2");
  CHECK_EQ(read({.entries = {hash(16, 1)}, .behind_algorithm = {}}), "1");
}

TEST_CASE("distrust: a list of an unknown kind is refused whole") {
  const std::string unknown = "unsupported_list";
  // A hash of a length that nobody has told us about, behind one that is known.
  for (const std::size_t length : {1u, 15u, 17u, 19u, 21u, 24u, 28u, 33u, 47u, 52u, 63u, 65u})
    CHECK_EQ(read({.entries = {hash(16, 1), hash(length, 2)}}), unknown);
  CHECK_EQ(read({.entries = {octets{}}}), unknown);
  CHECK_EQ(read({.envelope = made_list::of(0x2a, 3)}), unknown);
  CHECK_EQ(read({.type = made_list::of(0x2a, 3)}), unknown);
  CHECK_EQ(read({.usage = made_list::of(0x2b, 6, 1, 4, 1, 0x82, 0x37, 10, 3, 9)}), unknown);
  CHECK_EQ(read({.algorithm = made_list::of(0x2b, 0x0e, 3, 2, 26)}), unknown);
  CHECK_EQ(read({.second_usage = true}), unknown);
  CHECK_EQ(read({.with_version = true}), unknown);
}

TEST_CASE("distrust: an extension that has to be understood is refused, others are not") {
  const auto other = made_list::of(0x2a, 3);
  const auto sync = made_list::of(0x2b, 6, 1, 4, 1, 0x82, 0x37, 10, 3, 50);
  CHECK_EQ(read({.extension = other}), "0");
  CHECK_EQ(read({.extension = other, .critical = true}), "unsupported_list");
  CHECK_EQ(read({.extension = sync, .critical = true}), "0");
}

TEST_CASE("distrust: a damaged list is refused, at each length") {
  const auto extra = made_list::of(5, 0);
  CHECK_EQ(read({.entries = {hash(16, 1)}, .behind_entry = extra}), "unexpected_tag");
  CHECK_EQ(read({.entries = {hash(16, 1)}, .attributes = true, .behind_entry = extra}),
           "trailing_data");
  CHECK_EQ(read({.behind_list = extra}), "trailing_data");
  CHECK_EQ(read({.behind_all = extra}), "trailing_data");
  CHECK_EQ(read({.behind_algorithm = made_list::of(5, 0, 5, 0)}), "trailing_data");
  CHECK_EQ(read({.behind_algorithm = made_list::of(2, 1, 0)}), "unexpected_tag");
  const auto whole =
      made_list{.entries = {hash(16, 1)}, .extension = made_list::of(0x2a, 3)}.bytes();
  for (std::size_t n = 0; n < whole.size(); ++n) {
    const std::unique_ptr<std::byte[]> part(new std::byte[n]);
    std::memcpy(part.get(), whole.data(), n);
    CHECK(!distrust_list::parse({part.get(), n}).has_value());
  }
}

TEST_CASE("distrust: a server's own certificate, before anything else is said of it") {
  CHECK_EQ(judge({"leaf", "ica"}, {"root"}, {}), "ok");
  CHECK_EQ(judge({"leaf", "ica"}, {"root"}, {"leaf"}), "distrusted 0");
  CHECK_EQ(judge({"leaf"}, {}, {"leaf"}), "distrusted 0");
}

TEST_CASE("distrust: one above it, wherever the server puts it") {
  CHECK_EQ(judge({"leaf", "ica"}, {"root"}, {"ica"}), "distrusted 1");
  CHECK_EQ(judge({"leaf", "root384", "ica"}, {"root"}, {"ica"}), "distrusted 2");
  CHECK_EQ(judge({"leaf2", "ica", "ica2"}, {"root"}, {"ica"}), "distrusted 1");
  CHECK_EQ(judge({"leaf2", "ica", "ica2"}, {"root"}, {"ica2"}), "distrusted 2");
  // Of two, the lower one in the path is named, which came later here.
  CHECK_EQ(judge({"leaf2", "ica", "ica2"}, {"root"}, {"ica", "ica2"}), "distrusted 2");
}

TEST_CASE("distrust: one that is in no path is not the reason, and does no harm") {
  CHECK_EQ(judge({"leaf", "ica", "root384"}, {"root"}, {"root384"}), "ok");
  CHECK_EQ(judge({"leaf", "ica", "root384"}, {}, {"root384"}), "unknown_issuer 1");
  CHECK_EQ(judge({"leaf", "root384"}, {"root"}, {"root384"}), "unknown_issuer 0");
  // Trusted by nobody and distrusted at once: nobody knows it, which is what is said.
  CHECK_EQ(judge({"leaf", "ica"}, {}, {"ica"}), "unknown_issuer 0");
}

TEST_CASE("distrust: a chain that fails for another reason is searched once") {
  const std::vector<bytes> chain = {der_of("leaf"), der_of("ica")};
  refusing nobody, ica;
  ica.refused.push_back(der_of("ica"));
  CHECK(!verify_chain(chain, {}, now, reference_identity::none(), nobody).has_value());
  CHECK_EQ(nobody.calls, 1u);
  // The first search does not come to the signature, and the second does.
  CHECK(!verify_chain(chain, {}, now, reference_identity::none(), ica).has_value());
  CHECK_EQ(ica.calls, 1u);
}

TEST_CASE("distrust: a list of certificates answers as its system does, and moves with it") {
  const auto cert = *parse_trust_anchor(der_of("root"));
  certificate_list list;
  CHECK(!list.distrusts(cert));
  list.keep(std::make_unique<says>(true));
  CHECK(list.distrusts(cert));
  const certificate_list moved = std::move(list);
  CHECK(moved.distrusts(cert));
  certificate_list good;
  good.keep(std::make_unique<says>(false));
  CHECK(!good.distrusts(cert));

  accept_all signatures;
  const heeding_verifier heeds(signatures, moved), trusts(signatures, good);
  static_assert(distrusting_verifier<const heeding_verifier<accept_all, certificate_list>>);
  static_assert(!distrusting_verifier<accept_all>);
  CHECK(heeds.distrusts(cert) && !trusts.distrusts(cert));
  CHECK(heeds.verify(signature_algorithm::ed25519, cert.key, {}, {}));
}
