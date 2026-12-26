// The marks that Windows keeps beside a root, and what anchors_of makes of each, compared with
// what Windows itself says of a chain to that root; and certificates with another signature
// than the one in the store of the untrusted. Stores, chains and the engine lie in memory.
#include "engine_in_memory.hpp"
#include "p256_chain.hpp"
#include "stores_in_memory.hpp"
#include <cstdio>
#include <optional>
#include <span>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/x509/testing/made_list.hpp>

using namespace vtr;
using x509::testing::made_list;
using x509::windows::anchors_of;
using x509::windows::distrusted;
using x509::windows::store;

namespace {

constexpr x509::der::seconds issued = 1'748'736'000; // the server's certificate, 1 June 2025
constexpr x509::der::seconds in_2027 = 1'800'000'000;

::FILETIME as_filetime(x509::der::seconds at) {
  ::FILETIME out;
  std::memcpy(&out, filetime(at).data(), sizeof out);
  return out;
}

struct one_mark {
  ::DWORD kind;
  octets value;
};
constexpr ::DWORD until = CERT_NOT_BEFORE_FILETIME_PROP_ID;
constexpr ::DWORD until_uses = CERT_NOT_BEFORE_ENHKEY_USAGE_PROP_ID;
constexpr ::DWORD ended = CERT_DISALLOWED_FILETIME_PROP_ID;
constexpr ::DWORD ended_uses = CERT_DISALLOWED_ENHKEY_USAGE_PROP_ID;
constexpr ::DWORD names = CERT_ROOT_PROGRAM_NAME_CONSTRAINTS_PROP_ID;

// Lists of purposes, encoded.
const octets servers = made_list::of(0x30, 10, 6, 8, 0x2b, 6, 1, 5, 5, 7, 3, 1);
const octets clients = made_list::of(0x30, 10, 6, 8, 0x2b, 6, 1, 5, 5, 7, 3, 2);
const octets clients_and_servers =
    made_list::of(0x30, 20, 6, 8, 0x2b, 6, 1, 5, 5, 7, 3, 2, 6, 8, 0x2b, 6, 1, 5, 5, 7, 3, 1);
const octets no_use = made_list::of(0x30, 0);
const octets any_use = made_list::of(0x30, 6, 6, 4, 0x55, 0x1d, 0x25, 0);
// Limits of names, encoded: only what ends in .org, and only what ends in .com.
const octets only_org = made_list::of(0x30, 9, 0xa0, 7, 0x30, 5, 0x82, 3, 'o', 'r', 'g');
const octets only_com = made_list::of(0x30, 9, 0xa0, 7, 0x30, 5, 0x82, 3, 'c', 'o', 'm');

// Whether the root of `trusted` counts for the server's certificate, by our list.
bool counts(const store& trusted, x509::bytes server) {
  const store none = in_memory();
  try {
    const auto list = anchors_of(trusted.get(), distrusted(none.get(), {}));
    return !list.trusted().certificates_for(*x509::parse(server)).empty();
  } catch (const state_conflict&) { // nobody is left
    return false;
  }
}

struct chain_in_memory {
  store rest = in_memory();
  added server{rest, chain_server}, middle{rest, chain_middle};
};

} // namespace

TEST_CASE("x509-windows marks: each counts here as it does for Windows, or more strictly") {
  const struct {
    const char* what;
    std::vector<one_mark> marks;
    bool windows, ours;
  } rows[] = {
      {"nothing", {}, true, true},
      {"until the second of issue, for servers",
       {{until, filetime(issued)}, {until_uses, servers}},
       true,
       true},
      {"until a second before, for servers",
       {{until, filetime(issued - 1)}, {until_uses, servers}},
       false,
       false},
      {"until a second before, for clients and servers",
       {{until, filetime(issued - 1)}, {until_uses, clients_and_servers}},
       false,
       false},
      {"until a second before, for all", {{until, filetime(issued - 1)}}, false, false},
      {"until the second of issue, for all", {{until, filetime(issued)}}, true, true},
      {"until a second before, for clients",
       {{until, filetime(issued - 1)}, {until_uses, clients}},
       true,
       true},
      {"until a second before, for the purpose that stands for all",
       {{until, filetime(issued - 1)}, {until_uses, any_use}},
       true,
       true},
      {"until a second before, purposes damaged",
       {{until, filetime(issued - 1)}, {until_uses, octets(4)}},
       false,
       false},
      {"until a second before, an empty list of purposes",
       {{until, filetime(issued - 1)}, {until_uses, no_use}},
       false,
       false},
      {"until the second of issue, an empty list of purposes",
       {{until, filetime(issued)}, {until_uses, no_use}},
       true,
       true},
      {"until a second before, purposes of no byte",
       {{until, filetime(issued - 1)}, {until_uses, {}}},
       false,
       false},
      {"ended, an empty list of purposes",
       {{ended, filetime(issued - 1'000'000)}, {ended_uses, no_use}},
       false,
       false},
      {"for no purpose, by an empty list", {{CERT_ENHKEY_USAGE_PROP_ID, no_use}}, false, false},
      {"for clients", {{CERT_ENHKEY_USAGE_PROP_ID, clients}}, false, false},
      {"for clients and servers", {{CERT_ENHKEY_USAGE_PROP_ID, clients_and_servers}}, true, true},
      {"no date, for servers", {{until, {}}, {until_uses, servers}}, true, true},
      {"ended long ago", {{ended, filetime(issued - 1'000'000)}}, false, false},
      {"ends in 2030", {{ended, filetime(1'893'456'000)}}, false, false},
      {"ended, for clients",
       {{ended, filetime(issued - 1'000'000)}, {ended_uses, clients}},
       false,
       false},
      {"an end without a date", {{ended, {}}}, true, true},
      {"an end without a date, and until a second before",
       {{ended, {}}, {until, filetime(issued - 1)}},
       false,
       false},
      {"ended, and until the second of issue",
       {{ended, filetime(issued)}, {until, filetime(issued)}},
       false,
       false},
      // More strictly: a date of another size, which nobody has seen; and names, which are
      // left to Windows, for the names that it allows too.
      {"an end of four bytes", {{ended, octets(4)}}, true, false},
      {"names that this server has not", {{names, only_org}}, false, false},
      {"names that this server has", {{names, only_com}}, true, false},
      {"names of no byte", {{names, {}}}, true, true},
  };
  const chain_in_memory chain;
  for (const auto& row : rows) {
    std::printf("%s\n", row.what);
    const store trusted = in_memory();
    const added root(trusted, chain_root);
    for (const one_mark& mark : row.marks)
      root.mark(mark.kind, mark.value);
    const own_engine engine(trusted);
    CHECK_EQ(engine.faults_of(chain.server.cert, chain.rest.get(), as_filetime(in_2027)) == 0,
             row.windows);
    CHECK_EQ(counts(trusted, chain.server.der()), row.ours);
  }
  // A date of a size that is none counts as one that nobody meets.
  const store trusted = in_memory();
  const added root(trusted, chain_root);
  root.mark(until, octets(4));
  CHECK(!counts(trusted, chain.server.der()));
}

TEST_CASE("x509-windows marks: of the same root twice the strictest marks count") {
  const chain_in_memory chain;
  for (const one_mark& mark : {one_mark{until, filetime(issued - 1)},
                               one_mark{ended, filetime(issued)}, one_mark{names, only_org}}) {
    for (const bool marked_first : {true, false}) {
      const store trusted = in_memory();
      const added one(trusted, chain_root), two(trusted, chain_root);
      CHECK(counts(trusted, chain.server.der()));
      (marked_first ? one : two).mark(mark.kind, mark.value);
      CHECK(!counts(trusted, chain.server.der()));
    }
  }
}

TEST_CASE("x509-windows: a distrusted certificate with another signature as good is distrusted") {
  const chain_in_memory chain;
  const store trusted = in_memory(), other = in_memory(), none = in_memory();
  const added root(trusted, chain_root), server(other, chain_server_other_s),
      middle(other, chain_middle_other_s);
  // The other form is good to Windows too, or it would show nothing.
  const own_engine engine(trusted);
  CHECK_EQ(engine.faults_of(server.cert, other.get(), as_filetime(in_2027)), 0u);
  const struct {
    const char* pem;
    const added &same, &changed;
  } pairs[] = {{chain_server, chain.server, server}, {chain_middle, chain.middle, middle}};
  for (const auto& pair : pairs) {
    CHECK(!x509::der::equal(pair.same.der(), pair.changed.der()));
    const store untrusted = in_memory();
    const added refused(untrusted, pair.pem);
    const distrusted by_store(untrusted.get(), {}), nobody(none.get(), {});
    CHECK(by_store.names(pair.same.der()) && by_store.names(pair.changed.der()));
    CHECK(!nobody.names(pair.changed.der()));
    CHECK(!by_store.names(root.der()));
  }
}
