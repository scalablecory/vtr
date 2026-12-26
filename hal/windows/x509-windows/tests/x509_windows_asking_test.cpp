// windows_trust::authority_for: with a stand-in for Windows' function, for each thing that it
// may answer, and with the real one over an engine of the test's own, whose only root lies in
// memory. The machine's own engine is never asked: it may add an authority to the machine's list.
#include "engine_in_memory.hpp"
#include "own_engine.hpp"
#include "p256_chain.hpp"
#include "stores_in_memory.hpp"
#include <cstdint>
#include <string_view>
#include <utility>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/x509/testing/made_list.hpp>

using namespace vtr;
using x509::testing::made_list;
using x509::windows::chain_asker;
using x509::windows::distrusted;
using x509::windows::store;
using x509::windows::windows_trust;

namespace {

constexpr x509::der::seconds in_2027 = 1'800'000'000;

// What the stand-in answers, and what it was asked.
struct script {
  // The answer: `chains` chains, each of the server's certificate and `end`.
  ::PCCERT_CONTEXT server = nullptr, end = nullptr;
  bool answers = true;
  ::DWORD chains = 1, elements = 2;
  ::DWORD whole = 0, chain = 0, last = 0;         // error bits, of each part
  ::DWORD about_last = CERT_TRUST_IS_SELF_SIGNED; // and what is no error

  int asked = 0, freed = 0;
  ::HCERTCHAINENGINE engine = nullptr;
  ::DWORD flags = 0;
  std::uint64_t at = 0;
  octets own;
  int beside = 0;
  bool for_servers = false;

  ::CERT_CHAIN_ELEMENT parts[2]{};
  ::PCERT_CHAIN_ELEMENT part_list[2]{&parts[0], &parts[1]};
  ::CERT_SIMPLE_CHAIN simple{};
  ::PCERT_SIMPLE_CHAIN simple_list[2]{&simple, &simple};
  ::CERT_CHAIN_CONTEXT context{};
};
script* now_playing = nullptr;

// The authority that is shown for `sent`, or nothing.
octets shown(const windows_trust& windows, std::span<const x509::bytes> sent,
             x509::der::seconds at) {
  octets got;
  const auto take = [&](x509::bytes authority) {
    CHECK(got.empty()); // once
    if (now_playing != nullptr)
      CHECK_EQ(now_playing->freed, 0); // the bytes are still Windows'
    got.assign(authority.begin(), authority.end());
  };
  windows.authority_for(sent, at, take);
  return got;
}

BOOL WINAPI stand_in(::HCERTCHAINENGINE engine, ::PCCERT_CONTEXT cert, ::LPFILETIME time,
                     ::HCERTSTORE beside, ::PCERT_CHAIN_PARA wanted, ::DWORD flags, ::LPVOID,
                     ::PCCERT_CHAIN_CONTEXT* out) {
  script& s = *now_playing;
  ++s.asked;
  s.engine = engine;
  s.flags = flags;
  s.at = (std::uint64_t{time->dwHighDateTime} << 32) | time->dwLowDateTime;
  const auto own = std::as_bytes(std::span(cert->pbCertEncoded, cert->cbCertEncoded));
  s.own.assign(own.begin(), own.end());
  s.beside = 0;
  for (::PCCERT_CONTEXT each = nullptr;
       (each = ::CertEnumCertificatesInStore(beside, each)) != nullptr;)
    ++s.beside;
  const auto& uses = wanted->RequestedUsage;
  s.for_servers = uses.dwType == USAGE_MATCH_TYPE_AND && uses.Usage.cUsageIdentifier == 1 &&
                  std::string_view(uses.Usage.rgpszUsageIdentifier[0]) == szOID_PKIX_KP_SERVER_AUTH;
  if (!s.answers)
    return FALSE;
  s.parts[0].pCertContext = s.server;
  ::CERT_CHAIN_ELEMENT& last = s.parts[s.elements == 0 ? 0 : s.elements - 1];
  last.pCertContext = s.end;
  last.TrustStatus = {s.last, s.about_last};
  s.simple.TrustStatus = {s.chain, 0};
  s.simple.cElement = s.elements;
  s.simple.rgpElement = s.part_list;
  s.context.TrustStatus = {s.whole, 0};
  s.context.cChain = s.chains;
  s.context.rgpChain = s.simple_list;
  *out = &s.context;
  return TRUE;
}
void WINAPI stand_in_free(::PCCERT_CHAIN_CONTEXT given) {
  CHECK(given == &now_playing->context);
  ++now_playing->freed;
}

// A server's three certificates, and a Windows that answers with `script`.
struct fixture {
  store certificates = in_memory();
  added root{certificates, chain_root}, middle{certificates, chain_middle},
      server{certificates, chain_server};
  x509::bytes sent[2] = {server.der(), middle.der()};
  store nobody = in_memory();
  script plays;

  fixture() {
    plays.server = server.cert;
    plays.end = root.cert;
    now_playing = &plays;
  }
  ~fixture() { now_playing = nullptr; }
  fixture(const fixture&) = delete;
  fixture& operator=(const fixture&) = delete;
  octets ask(x509::der::seconds at = in_2027, octets list = {}) {
    const windows_trust windows(distrusted(nobody.get(), std::move(list)),
                                {HCCE_LOCAL_MACHINE, &stand_in, &stand_in_free});
    plays.freed = 0;
    return shown(windows, sent, at);
  }
  bool finds_the_root(octets list = {}) {
    const octets got = ask(in_2027, std::move(list));
    CHECK_EQ(plays.freed, plays.answers ? 1 : 0);
    CHECK(got.empty() || got == octets(root.der().begin(), root.der().end()));
    return !got.empty();
  }
};

} // namespace

TEST_CASE("x509-windows asks: for the server's chain, at the time given, without a network") {
  fixture f;
  CHECK(f.finds_the_root());
  CHECK_EQ(f.plays.asked, 1);
  CHECK(f.plays.engine == HCCE_LOCAL_MACHINE); // the one that it was given
  CHECK_EQ(f.plays.flags, ::DWORD{CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL | CERT_CHAIN_DISABLE_AIA});
  CHECK(f.plays.own == octets(f.server.der().begin(), f.server.der().end()));
  CHECK_EQ(f.plays.beside, 1);
  CHECK(f.plays.for_servers);
  // Units of 100 ns since 1601, by Python.
  CHECK_EQ(f.plays.at, 134'444'736'000'000'000u);
  // A time that no certificate can name is no time that wraps.
  (void)f.ask(INT64_MAX);
  CHECK_EQ(f.plays.at, 2'650'467'744'000'000'000u);
  (void)f.ask(INT64_MIN);
  CHECK_EQ(f.plays.at, 116'444'736'000'000'000u);
}

TEST_CASE("x509-windows asks: only an answer without any fault counts") {
  fixture f;
  // Every bit alone, in each of the three places, those that Windows does not define too.
  for (::DWORD script::* const place : {&script::whole, &script::chain, &script::last}) {
    for (int bit = 0; bit < 32; ++bit) {
      f.plays.*place = ::DWORD{1} << bit;
      CHECK(!f.finds_the_root());
    }
    f.plays.*place = 0;
    CHECK(f.finds_the_root());
  }
  f.plays.chains = 2;
  CHECK(!f.finds_the_root());
  f.plays.chains = 0;
  CHECK(!f.finds_the_root());
  f.plays.chains = 1;
  f.plays.elements = 0;
  CHECK(!f.finds_the_root());
  f.plays.elements = 2;
  f.plays.about_last = CERT_TRUST_HAS_EXACT_MATCH_ISSUER; // it ends at no root
  CHECK(!f.finds_the_root());
  f.plays.about_last |= CERT_TRUST_IS_SELF_SIGNED;
  CHECK(f.finds_the_root());
  f.plays.answers = false;
  CHECK(!f.finds_the_root());
}

TEST_CASE("x509-windows asks: a root that is distrusted, or not for servers, is not taken") {
  // MD5 of its public key's bits, by Python.
  const octets key = made_list::of(0xac, 0x25, 0xe3, 0xe3, 0xb8, 0xa5, 0x2b, 0x7e, 0xd1, 0x6c, 0x38,
                                   0x22, 0x27, 0x24, 0x51, 0x39);
  fixture f;
  CHECK(!f.finds_the_root(made_list{.entries = {key}}.bytes()));
  CHECK(f.finds_the_root(made_list{.entries = {octets(16)}}.bytes()));
  {
    const added refused(f.nobody, chain_root);
    CHECK(!f.finds_the_root());
  }
  fixture g;
  g.root.only_for(szOID_PKIX_KP_CLIENT_AUTH);
  CHECK(!g.finds_the_root());
  g.root.only_for(szOID_PKIX_KP_SERVER_AUTH);
  CHECK(g.finds_the_root());
  g.root.mark(CERT_DISALLOWED_FILETIME_PROP_ID, {});
  CHECK(g.finds_the_root());
  // Windows has judged the chain with the names and the date that it knows for this root.
  g.root.mark(CERT_ROOT_PROGRAM_NAME_CONSTRAINTS_PROP_ID, octets(9));
  g.root.mark(CERT_NOT_BEFORE_FILETIME_PROP_ID, octets(8));
  CHECK(g.finds_the_root());
  g.root.mark(CERT_DISALLOWED_FILETIME_PROP_ID, octets(8));
  CHECK(!g.finds_the_root());
}

TEST_CASE("x509-windows asks: nothing sent, or nothing that Windows can read") {
  fixture f;
  const windows_trust windows(distrusted(f.nobody.get(), {}), {nullptr, &stand_in, &stand_in_free});
  CHECK(shown(windows, {}, in_2027).empty());
  const octets broken(7);
  const x509::bytes only_broken[] = {broken};
  CHECK(shown(windows, only_broken, in_2027).empty());
  CHECK_EQ(f.plays.asked, 0);
  // Beside a good one it is left out.
  const x509::bytes with_broken[] = {f.server.der(), broken, f.middle.der()};
  CHECK(!shown(windows, with_broken, in_2027).empty());
  CHECK_EQ(f.plays.beside, 1);
}

TEST_CASE("x509-windows tests: asking one of the machine's own engines ends the program") {
  using x509::testing::may_ask_for_a_chain;
  CHECK(!may_ask_for_a_chain(nullptr));
  CHECK(!may_ask_for_a_chain(HCCE_LOCAL_MACHINE));
  CHECK(!may_ask_for_a_chain(HCCE_SERIAL_LOCAL_MACHINE));
  int own = 0;
  CHECK(may_ask_for_a_chain(&own));
  // Without a certificate, so that Windows would refuse the call should it get that far.
  CHECK(vtr::testing::panics([] {
    (void)::CertGetCertificateChain(nullptr, nullptr, nullptr, nullptr, nullptr, 0, nullptr,
                                    nullptr);
  }));
  // The library's call goes the same way.
  CHECK(vtr::testing::panics([] {
    (void)chain_asker{}.get(nullptr, nullptr, nullptr, nullptr, nullptr, 0, nullptr, nullptr);
  }));
}

TEST_CASE("x509-windows asks: the real function finds the root that its engine has") {
  const store trusted = in_memory(), strange = in_memory(), rest = in_memory(), none = in_memory();
  const added root(trusted, chain_root), middle(rest, chain_middle), server(rest, chain_server),
      client(rest, chain_client), other(strange, chain_middle);
  const own_engine knows(trusted), knows_not(strange);
  const x509::bytes whole[] = {server.der(), middle.der()}, alone[] = {server.der()},
                    of_client[] = {client.der(), middle.der()};
  const auto finds = [&](const own_engine& engine, std::span<const x509::bytes> sent,
                         x509::der::seconds at) {
    const windows_trust windows(distrusted(none.get(), {}), {.engine = engine.handle});
    const octets got = shown(windows, sent, at);
    CHECK(got.empty() || got == octets(root.der().begin(), root.der().end()));
    return !got.empty();
  };
  CHECK(finds(knows, whole, in_2027));
  CHECK(!finds(knows, alone, in_2027));
  CHECK(!finds(knows, of_client, in_2027));
  CHECK(!finds(knows, whole, 1'900'000'000)); // 2030: they have expired
  CHECK(!finds(knows_not, whole, in_2027));
}
